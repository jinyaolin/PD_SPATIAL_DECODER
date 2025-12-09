#include "m_pd.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

#define MAX_SOURCES 64
#define HEAD_RADIUS 0.0875f // meters
#define SPEED_OF_SOUND 343.0f // m/s
#define DELAY_BUF_SIZE 4096 
#define TWO_PI 6.28318530718f
#define PI 3.14159265359f
#define SMOOTH_COEFF 0.002f // Smoothing factor (approx 10ms time constant at 44.1k)

static t_class *binaural_class;

typedef struct _binaural_source {
    t_float x_pos;
    t_float y_pos;
    
    // Delay Parameters
    t_float target_delay_l;
    t_float target_delay_r;
    t_float current_delay_l;
    t_float current_delay_r;
    
    // Gain Parameters (smoothed)
    t_float target_gain_l;
    t_float target_gain_r;
    t_float current_gain_l;
    t_float current_gain_r;
    
    // Filter Parameters (smoothed)
    t_float target_lpf_coeff_l;
    t_float target_lpf_coeff_r;
    t_float current_lpf_coeff_l;
    t_float current_lpf_coeff_r;
    
    // Filter State
    t_float lpf_state_l;
    t_float lpf_state_r;
    
    t_sample *delay_buf;
    int write_ptr;
} t_binaural_source;

typedef struct _binaural {
    t_object x_obj;
    int n_sources;
    t_binaural_source sources[MAX_SOURCES];
    t_float f_dummy;
    t_sample **input_vecs; 
} t_binaural;

// Woodworth Model Calculation
static void calculate_hrtf_params(t_binaural_source *s) {
    float x = s->x_pos;
    float y = s->y_pos;
    
    // Safety
    if (isnan(x)) x = 0;
    if (isnan(y)) y = 1;
    
    // Distance attenuation
    float dist = sqrtf(x*x + y*y);
    float gain = 1.0f / (dist > 0.2f ? dist : 0.2f);
    s->target_gain_l = gain;
    s->target_gain_r = gain;

    // Azimuth: User Coordinates (X=Right, Y=Front)
    float az0 = atan2f(x, y); 
    
    // Right Ear Angle
    float angle_R = fabsf(az0 - (PI/2.0f));
    while(angle_R > PI) angle_R = TWO_PI - angle_R;
    
    float delay_R_sec;
    if (angle_R < PI/2) delay_R_sec = (HEAD_RADIUS/SPEED_OF_SOUND) * (1.0f - cosf(angle_R)); 
    else delay_R_sec = (HEAD_RADIUS/SPEED_OF_SOUND) * (angle_R - PI/2 + 1.0f);
    
    // Left Ear Angle
    float angle_L = fabsf(az0 - (-PI/2.0f));
    while(angle_L > PI) angle_L = TWO_PI - angle_L;
    
    float delay_L_sec;
    if (angle_L < PI/2) delay_L_sec = (HEAD_RADIUS/SPEED_OF_SOUND) * (1.0f - cosf(angle_L));
    else delay_L_sec = (HEAD_RADIUS/SPEED_OF_SOUND) * (angle_L - PI/2 + 1.0f);
    
    s->target_delay_l = delay_L_sec * sys_getsr();
    s->target_delay_r = delay_R_sec * sys_getsr();

    // ILD / Shadow Filter Coeffs
    float bright_L = (cosf(angle_L) + 1.0f) * 0.5f; 
    float bright_R = (cosf(angle_R) + 1.0f) * 0.5f;
    
    s->target_lpf_coeff_l = 0.1f + 0.8f * bright_L;
    s->target_lpf_coeff_r = 0.1f + 0.8f * bright_R;
}

static t_int *binaural_perform(t_int *w) {
    t_binaural *x = (t_binaural *)(w[1]);
    int n = (int)(w[2]);
    t_sample **ins = x->input_vecs;
    t_sample *out_l = (t_sample *)(w[3]);
    t_sample *out_r = (t_sample *)(w[4]);
    
    memset(out_l, 0, n * sizeof(t_sample));
    memset(out_r, 0, n * sizeof(t_sample));
    
    for (int i = 0; i < x->n_sources; i++) {
        t_binaural_source *s = &x->sources[i];
        t_sample *in = ins[i];
        
        for (int k = 0; k < n; k++) {
            // Write input
            s->delay_buf[s->write_ptr] = in[k];
            
            // --- SMOOTHING PARAMETERS (Linear Interpolation) ---
            s->current_delay_l += (s->target_delay_l - s->current_delay_l) * SMOOTH_COEFF;
            s->current_delay_r += (s->target_delay_r - s->current_delay_r) * SMOOTH_COEFF;
            
            s->current_gain_l += (s->target_gain_l - s->current_gain_l) * SMOOTH_COEFF;
            s->current_gain_r += (s->target_gain_r - s->current_gain_r) * SMOOTH_COEFF;
            
            s->current_lpf_coeff_l += (s->target_lpf_coeff_l - s->current_lpf_coeff_l) * SMOOTH_COEFF;
            s->current_lpf_coeff_r += (s->target_lpf_coeff_r - s->current_lpf_coeff_r) * SMOOTH_COEFF;
            // ----------------------------------------------------
            
            // Read Interpolated Delay
            float rd_l = s->write_ptr - s->current_delay_l;
            float rd_r = s->write_ptr - s->current_delay_r;
            while(rd_l < 0) rd_l += DELAY_BUF_SIZE;
            while(rd_r < 0) rd_r += DELAY_BUF_SIZE;
            while(rd_l >= DELAY_BUF_SIZE) rd_l -= DELAY_BUF_SIZE;
            while(rd_r >= DELAY_BUF_SIZE) rd_r -= DELAY_BUF_SIZE;
            
            int idx_l = (int)rd_l;
            int idx_r = (int)rd_r;
            float frac_l = rd_l - idx_l;
            float frac_r = rd_r - idx_r;
            int idx_l2 = (idx_l + 1) % DELAY_BUF_SIZE;
            int idx_r2 = (idx_r + 1) % DELAY_BUF_SIZE;
            
            t_sample val_l = s->delay_buf[idx_l]*(1.0f-frac_l) + s->delay_buf[idx_l2]*frac_l;
            t_sample val_r = s->delay_buf[idx_r]*(1.0f-frac_r) + s->delay_buf[idx_r2]*frac_r;
            
            // Apply Lowpass Filter
            s->lpf_state_l += s->current_lpf_coeff_l * (val_l - s->lpf_state_l);
            s->lpf_state_r += s->current_lpf_coeff_r * (val_r - s->lpf_state_r);
            
            // Apply Gain and Mix
            out_l[k] += s->lpf_state_l * s->current_gain_l;
            out_r[k] += s->lpf_state_r * s->current_gain_r;
            
            s->write_ptr = (s->write_ptr + 1) % DELAY_BUF_SIZE;
        }
    }
    
    return (w + 5);
}

static void binaural_dsp(t_binaural *x, t_signal **sp) {
    for(int i=0; i<x->n_sources; i++) {
        x->input_vecs[i] = sp[i]->s_vec;
    }
    t_sample *out_l = sp[x->n_sources]->s_vec;
    t_sample *out_r = sp[x->n_sources+1]->s_vec;
    
    dsp_add(binaural_perform, 4, x, sp[0]->s_n, out_l, out_r);
}

static void binaural_list(t_binaural *x, t_symbol *s, int argc, t_atom *argv) {
    if (argc >= 3) {
        int idx = (int)atom_getfloat(argv);
        float px = atom_getfloat(argv+1);
        float py = atom_getfloat(argv+2);
        
        // Debug
        // post("binaural: ch %d -> %.2f, %.2f", idx, px, py);

        idx = idx - 1; 
        if (idx >= 0 && idx < x->n_sources) {
            x->sources[idx].x_pos = px;
            x->sources[idx].y_pos = py;
            calculate_hrtf_params(&x->sources[idx]);
        } else {
             post("binaural: index %d out of range", idx+1);
        }
    } else {
        post("binaural: invalid message. Usage: [n x y]");
    }
}

static void *binaural_new(t_floatarg f) {
    t_binaural *x = (t_binaural *)pd_new(binaural_class);
    x->n_sources = (int)f;
    if (x->n_sources < 1) x->n_sources = 1;
    if (x->n_sources > MAX_SOURCES) x->n_sources = MAX_SOURCES;
    
    x->input_vecs = (t_sample **)getbytes(x->n_sources * sizeof(t_sample *));
    
    for(int i=1; i<x->n_sources; i++) {
        signalinlet_new(&x->x_obj, x->sources[i].x_pos); 
    }
    
    outlet_new(&x->x_obj, &s_signal); 
    outlet_new(&x->x_obj, &s_signal); 
    
    for(int i=0; i<x->n_sources; i++) {
        x->sources[i].delay_buf = (t_sample *)getbytes(DELAY_BUF_SIZE * sizeof(t_sample));
        memset(x->sources[i].delay_buf, 0, DELAY_BUF_SIZE * sizeof(t_sample));
        x->sources[i].write_ptr = 0;
        
        x->sources[i].lpf_state_l = 0;
        x->sources[i].lpf_state_r = 0;
        
        // Initialize Pos
        x->sources[i].x_pos = 0;
        x->sources[i].y_pos = 1;
        calculate_hrtf_params(&x->sources[i]);
        
        // Init Currents to Targets (No fade-in on start)
        x->sources[i].current_delay_l = x->sources[i].target_delay_l;
        x->sources[i].current_delay_r = x->sources[i].target_delay_r;
        x->sources[i].current_gain_l = x->sources[i].target_gain_l;
        x->sources[i].current_gain_r = x->sources[i].target_gain_r;
        x->sources[i].current_lpf_coeff_l = x->sources[i].target_lpf_coeff_l;
        x->sources[i].current_lpf_coeff_r = x->sources[i].target_lpf_coeff_r;
    }

    return (void *)x;
}

static void binaural_free(t_binaural *x) {
    if (x->input_vecs) freebytes(x->input_vecs, x->n_sources * sizeof(t_sample *));
    for(int i=0; i<x->n_sources; i++) {
        if (x->sources[i].delay_buf) freebytes(x->sources[i].delay_buf, DELAY_BUF_SIZE * sizeof(t_sample));
    }
}

void binaural_setup(void) {
    binaural_class = class_new(gensym("binaural"),
        (t_newmethod)binaural_new,
        (t_method)binaural_free,
        sizeof(t_binaural),
        CLASS_DEFAULT,
        A_DEFFLOAT, 0);
    
    CLASS_MAINSIGNALIN(binaural_class, t_binaural, f_dummy);
    class_addmethod(binaural_class, (t_method)binaural_dsp, gensym("dsp"), A_CANT, 0);
    class_addlist(binaural_class, binaural_list);
}
