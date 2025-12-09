#include "m_pd.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

#define MAX_SOURCES 64
#define MAX_SPEAKERS 64
#define SPEED_OF_SOUND 343.0f // m/s
#define MAX_DELAY_MS 100 // Maximum delay in ms
#define SMOOTH_COEFF 0.05f 

static t_class *wfs_class;

typedef struct _vec3 {
    t_float x;
    t_float y;
    t_float z;
} t_vec3;

typedef struct _wfs_speaker {
    t_vec3 pos;
    t_int active;
} t_wfs_speaker;

typedef struct _wfs_source {
    t_vec3 pos;
    // Ring buffer for delay
    t_sample *delay_line;
    int write_idx;
    int buffer_size; // Power of two preferably
} t_wfs_source;

typedef struct _wfs {
    t_object x_obj;
    t_int n_in;
    t_int m_out;
    
    t_outlet *x_out; // Multichannel Outlet

    t_wfs_source sources[MAX_SOURCES];
    t_wfs_speaker speakers[MAX_SPEAKERS];
    
    t_sample   *input_vecs[MAX_SOURCES]; 
    
    t_float f_dummy;
    t_float sr; // Sample rate
} t_wfs;

// -------------------------------------------------------------------------
// Helpers
// -------------------------------------------------------------------------
static void vec3_set(t_vec3 *v, float x, float y, float z) {
    v->x = x; v->y = y; v->z = z;
}

// Distance squared
static float vec3_dist_sq(t_vec3 a, t_vec3 b) {
    float dx = a.x - b.x;
    float dy = a.y - b.y;
    float dz = a.z - b.z;
    return dx*dx + dy*dy + dz*dz;
}

// -------------------------------------------------------------------------
// DSP
// -------------------------------------------------------------------------
static t_int *wfs_perform(t_int *w) {
    t_wfs *x = (t_wfs *)(w[1]);
    int n = (int)(w[2]);
    t_sample **in_vecs = (t_sample **)(w[3]);
    t_sample *out = (t_sample *)(w[4]);
    
    float sr_enc = x->sr;
    float inv_sos = 1.0f / SPEED_OF_SOUND;

    // Clear output
    memset(out, 0, n * x->m_out * sizeof(t_sample));

    for(int s=0; s<x->n_in; s++) {
        t_wfs_source *src = &x->sources[s];
        t_sample *in = in_vecs[s];
        
        int mask = src->buffer_size - 1;
        
        // Write block to delay line
        for(int k=0; k<n; k++) {
            src->delay_line[src->write_idx] = in[k];
            src->write_idx = (src->write_idx + 1) & mask;
        }
        
        // Pre-calcs for this source's write ptr at START of block?
        // Actually we just wrote N samples. 
        // The read head depends on delay.
        // Current write_idx points to "future" (next slot).
        // Sample at time T is at (write_idx - n + k).
        
        int current_write_base = src->write_idx - n; 
        
        for(int i=0; i<x->m_out; i++) {
            if (!x->speakers[i].active) continue;
            
            t_vec3 spk_pos = x->speakers[i].pos; // Optim: cache
            t_vec3 src_pos = src->pos;
            
            float dist_sq = vec3_dist_sq(src_pos, spk_pos);
            float dist = sqrtf(dist_sq);
            
            // 1. Amplitude Attenuation (1 / distance)
            // Clamp min dist to avoid infinity
            float gain = 1.0f / (dist > 0.1f ? dist : 0.1f);
            
            // 2. Time Delay
            // delay (s) = dist / 343
            // delay (samples) = delay_s * sr
            float delay_samples = dist * inv_sos * sr_enc;
            
            // Limit delay
            if (delay_samples > src->buffer_size - n - 1) 
                delay_samples = src->buffer_size - n - 1; 
                // Safety margin
            
            // Render block
            for(int k=0; k<n; k++) {
                // Read from delay line
                // "Now" is (write_base + k)
                // Delayed read is (now - delay)
                
                float read_pos = (current_write_base + k) - delay_samples;
                
                // Wrap logic for read_pos
                // Since buffer_size is power of 2, bitwise AND doesn't work for float
                // But we can cast to int for integer part
                
                // Better: normalize to positive range before mod
                while (read_pos < 0) read_pos += src->buffer_size;
                while (read_pos >= src->buffer_size) read_pos -= src->buffer_size;
                
                int r1 = (int)read_pos;
                int r2 = (r1 + 1) & mask;
                float frac = read_pos - r1;
                
                t_sample s1 = src->delay_line[r1];
                t_sample s2 = src->delay_line[r2];
                
                // Linear Interpolation
                t_sample val = s1 + frac * (s2 - s1);
                
                // Accumulate
                out[i * n + k] += val * gain;
            }
        }
    }
    
    return (w + 5);
}

static void wfs_dsp(t_wfs *x, t_signal **sp) {
    x->sr = sp[0]->s_sr;
    signal_setmultiout(&sp[x->n_in], x->m_out);
    
    for(int i=0; i<x->n_in; i++) {
        x->input_vecs[i] = sp[i]->s_vec;
    }
    t_sample *out = sp[x->n_in]->s_vec;
    int n = sp[0]->s_n;
    
    // Check/Resize buffers if SR changed drastically? 
    // Usually fixed buffer size is safe if generous enough.
    
    dsp_add(wfs_perform, 4, x, n, x->input_vecs, out);
}

// -------------------------------------------------------------------------
// Messages
// -------------------------------------------------------------------------
static void wfs_anything(t_wfs *x, t_symbol *s, int argc, t_atom *argv) {
    const char *sel = s->s_name;
    
    if (strncmp(sel, "/obj/", 5) == 0) {
        int idx = atoi(sel + 5);
        if (idx >= 1 && idx <= x->n_in && argc >= 3) {
             x->sources[idx-1].pos.x = atom_getfloat(argv);
             x->sources[idx-1].pos.y = atom_getfloat(argv+1);
             x->sources[idx-1].pos.z = atom_getfloat(argv+2);
        }
    }
    else if (strncmp(sel, "/speaker/", 9) == 0) {
        int idx = atoi(sel + 9);
        if (idx >= 1 && idx <= x->m_out && argc >= 3) {
             x->speakers[idx-1].pos.x = atom_getfloat(argv);
             x->speakers[idx-1].pos.y = atom_getfloat(argv+1);
             x->speakers[idx-1].pos.z = atom_getfloat(argv+2);
             x->speakers[idx-1].active = 1;
        }
    }
}

// -------------------------------------------------------------------------
// Construction
// -------------------------------------------------------------------------
static void *wfs_new(t_symbol *s, int argc, t_atom *argv) {
    (void)s;
    t_wfs *x = (t_wfs *)pd_new(wfs_class);
    memset(((char *)x) + sizeof(t_object), 0, sizeof(t_wfs) - sizeof(t_object));
    
    x->n_in = 1;
    x->m_out = 2;
    x->sr = 44100;
    
    if (argc >= 1) x->n_in = atom_getint(argv);
    if (argc >= 2) x->m_out = atom_getint(argv+1);
    
    if (x->n_in < 1) x->n_in = 1;
    if (x->n_in > MAX_SOURCES) x->n_in = MAX_SOURCES;
    if (x->m_out < 1) x->m_out = 1;
    if (x->m_out > MAX_SPEAKERS) x->m_out = MAX_SPEAKERS;
    
    // Init Delay Lines
    int buf_samps = 1;
    // Calc needed size: max delay 100ms @ 96k = ~9600. Next POW2 = 16384.
    // Let's safe alloc 32768 (approx 340ms @ 96k)
    int target_size = 32768; // 2^15
    
    for(int i=0; i<x->n_in; i++) {
        x->sources[i].buffer_size = target_size;
        x->sources[i].delay_line = (t_sample *)getbytes(target_size * sizeof(t_sample));
        memset(x->sources[i].delay_line, 0, target_size * sizeof(t_sample));
        x->sources[i].write_idx = 0;
        
        // Create inlet
        if(i > 0) signalinlet_new(&x->x_obj, 0); 
    }
    
    x->x_out = outlet_new(&x->x_obj, &s_signal);
    
    return (void *)x;
}

static void wfs_free(t_wfs *x) {
    for(int i=0; i<x->n_in; i++) {
        if (x->sources[i].delay_line) {
            freebytes(x->sources[i].delay_line, x->sources[i].buffer_size * sizeof(t_sample));
        }
    }
}

void wfs_setup(void) {
    wfs_class = class_new(gensym("wfs"),
        (t_newmethod)wfs_new,
        (t_method)wfs_free,
        sizeof(t_wfs),
        CLASS_DEFAULT | CLASS_MULTICHANNEL, 
        A_GIMME, 0); 
    
    CLASS_MAINSIGNALIN(wfs_class, t_wfs, f_dummy);
    class_addmethod(wfs_class, (t_method)wfs_dsp, gensym("dsp"), A_CANT, 0);
    class_addanything(wfs_class, wfs_anything);
}
