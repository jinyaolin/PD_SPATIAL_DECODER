#include "m_pd.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

#define MAX_SOURCES 64
#define MAX_SPEAKERS 64
#define SMOOTH_COEFF 0.005f
#define PI 3.14159265359f

static t_class *ambi_class;

typedef struct _vec3 {
    t_float x;
    t_float y;
    t_float z;
} t_vec3;

typedef struct _ambi_speaker {
    t_vec3 pos;       
    t_int active;
} t_ambi_speaker;

typedef struct _ambi_source {
    t_vec3 pos;
    t_float gains[MAX_SPEAKERS];  
    t_float current_gains[MAX_SPEAKERS]; 
} t_ambi_source;

typedef struct _ambi {
    t_object x_obj;
    t_int n_in;
    t_int m_out; 
    
    t_outlet *x_out; 

    t_ambi_source sources[MAX_SOURCES];
    t_ambi_speaker speakers[MAX_SPEAKERS];
    
    t_sample   *x_outvec; 
    t_sample   *input_vecs[MAX_SOURCES];
    
    t_float f_dummy;
    t_int order; // 1 to 7
} t_ambi;

// -------------------------------------------------------------------------
// Vector Math Helpers
// -------------------------------------------------------------------------
static void vec3_normalize(t_vec3 *v) {
    float mag = sqrtf(v->x * v->x + v->y * v->y + v->z * v->z);
    if (mag > 0.00001f) {
        v->x /= mag;
        v->y /= mag;
        v->z /= mag;
    } else {
        v->x = 0; v->y = 1; v->z = 0;
    }
}

static float vec3_dot(t_vec3 a, t_vec3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

// -------------------------------------------------------------------------
// Legendre Polynomials
// -------------------------------------------------------------------------
// Recursive calculation of P_n(x)
static float calc_legendre(int n, float x) {
    if (n == 0) return 1.0f;
    if (n == 1) return x;
    
    float p0 = 1.0f;
    float p1 = x;
    float pn = 0.0f;
    
    for (int k = 2; k <= n; k++) {
        pn = ((2.0f * k - 1.0f) * x * p1 - (k - 1.0f) * p0) / (float)k;
        p0 = p1;
        p1 = pn;
    }
    return p1;
}

// -------------------------------------------------------------------------
// Core Ambi Logic
// -------------------------------------------------------------------------

static void ambi_calculate_gains(t_ambi *x, int source_idx) {
    t_ambi_source *src = &x->sources[source_idx];
    t_vec3 src_pos = src->pos;
    
    float total_energy = 0.0f;

    for(int i=0; i<x->m_out; i++) {
        if (!x->speakers[i].active) {
            src->gains[i] = 0.0f;
            continue;
        }

        t_vec3 spk_pos = x->speakers[i].pos;
        float cos_theta = vec3_dot(src_pos, spk_pos);
        
        // Clamp for safety
        if (cos_theta > 1.0f) cos_theta = 1.0f;
        if (cos_theta < -1.0f) cos_theta = -1.0f;

        // Sampling Decoder Summation:
        // Gain = Sum_{n=0}^{N} (2n+1) * P_n(cos_theta)
        // Note: This produces the "Max-rE" or "Basic" decoding depending on weights.
        // We use basic "in-phase" summation here for simplicity, or slightly modified.
        // Standard "Basic" decoder (hyper-cardioid stacking):
        
        float gain_sum = 0.0f;
        for (int n = 0; n <= x->order; n++) {
            // Standard HOA weighting often includes a normalization factor?
            // For a "Sampling Decoder" (panning on sphere), simple sum of weighted Legendre is standard.
            // (2n+1) factor ensures "sharpness" increases with order.
            
            // However, "Basic" decoding often yields negative lobes.
            // "Max-rE" or "In-Phase" uses windowing coefficients to ensure positive gains (if desired).
            // User requested Standard Order decoding. We'll use the raw series which approximates a Dirac delta.
            
            // To make it behave like a nice panner, we can apply "Max-rE" weights if we want no negative phase.
            // But let's stick to standard raw summation first as requested (Order N).
            
            gain_sum += (2.0f * n + 1.0f) * calc_legendre(n, cos_theta);
        }
        
        src->gains[i] = gain_sum;
        total_energy += gain_sum * gain_sum;
    }
    
    // Normalize for Constant Power
    if (total_energy > 0.0001f) {
        float scale = 1.0f / sqrtf(total_energy);
        for(int i=0; i<x->m_out; i++) {
            src->gains[i] *= scale;
        }
    }
}

// -------------------------------------------------------------------------
// DSP
// -------------------------------------------------------------------------
static t_int *ambi_perform(t_int *w) {
    t_ambi *x = (t_ambi *)(w[1]);
    int n = (int)(w[2]);
    t_sample **in_vecs = (t_sample **)(w[3]);
    t_sample *out = (t_sample *)(w[4]); 
    
    memset(out, 0, n * x->m_out * sizeof(t_sample));
    
    for(int s=0; s<x->n_in; s++) {
        t_sample *in = in_vecs[s];
        t_ambi_source *src = &x->sources[s];
        
        for(int k=0; k<n; k++) {
            t_sample signal = in[k];
            for(int i=0; i<x->m_out; i++) {
                src->current_gains[i] += (src->gains[i] - src->current_gains[i]) * SMOOTH_COEFF;
                out[i * n + k] += signal * src->current_gains[i];
            }
        }
    }
    
    return (w + 5);
}

static void ambi_dsp(t_ambi *x, t_signal **sp) {
    signal_setmultiout(&sp[x->n_in], x->m_out);
    
    for(int i=0; i<x->n_in; i++) {
        x->input_vecs[i] = sp[i]->s_vec;
    }
    t_sample *out = sp[x->n_in]->s_vec;
    
    int n = sp[0]->s_n;
    dsp_add(ambi_perform, 4, x, n, x->input_vecs, out);
}

// -------------------------------------------------------------------------
// Messages
// -------------------------------------------------------------------------
static void ambi_set_order(t_ambi *x, t_floatarg f) {
    int order = (int)f;
    if (order < 1) order = 1;
    if (order > 7) order = 7;
    x->order = order;
    
    // Recalc
    for(int i=0; i<x->n_in; i++) {
        ambi_calculate_gains(x, i);
    }
    post("ambi: order set to %d", x->order);
}

static void ambi_anything(t_ambi *x, t_symbol *s, int argc, t_atom *argv) {
    const char *sel = s->s_name;
    
    if (strcmp(sel, "order") == 0 && argc >= 1) {
        ambi_set_order(x, atom_getfloat(argv));
        return;
    }
    
    if (strncmp(sel, "/obj/", 5) == 0) {
        int idx = atoi(sel + 5);
        if (idx >= 1 && idx <= x->n_in && argc >= 3) {
             t_float px = atom_getfloat(argv);
             t_float py = atom_getfloat(argv+1);
             t_float pz = atom_getfloat(argv+2);
             
             t_vec3 v = {px, py, pz};
             vec3_normalize(&v);
             x->sources[idx-1].pos = v;
             ambi_calculate_gains(x, idx-1);
        }
    }
    else if (strncmp(sel, "/speaker/", 9) == 0) {
        int idx = atoi(sel + 9);
        if (idx >= 1 && idx <= x->m_out && argc >= 3) {
             t_float px = atom_getfloat(argv);
             t_float py = atom_getfloat(argv+1);
             t_float pz = atom_getfloat(argv+2);
             
             t_vec3 v = {px, py, pz};
             vec3_normalize(&v); 
             x->speakers[idx-1].pos = v;
             x->speakers[idx-1].active = 1;

             for(int i=0; i<x->n_in; i++) {
                 ambi_calculate_gains(x, i);
             }
             // post("ambi: set speaker %d: %.2f %.2f %.2f", idx, px, py, pz);
        }
    }
}

// -------------------------------------------------------------------------
// Construction
// -------------------------------------------------------------------------
static void *ambi_new(t_symbol *s, int argc, t_atom *argv) {
    (void)s;
    t_ambi *x = (t_ambi *)pd_new(ambi_class);
    memset(((char *)x) + sizeof(t_object), 0, sizeof(t_ambi) - sizeof(t_object));
    
    x->n_in = 1;
    x->m_out = 2;
    x->order = 1; // Default
    
    if (argc >= 1) x->n_in = atom_getint(argv);
    if (argc >= 2) x->m_out = atom_getint(argv+1);
    
    if (x->n_in < 1) x->n_in = 1;
    if (x->n_in > MAX_SOURCES) x->n_in = MAX_SOURCES;
    if (x->m_out < 1) x->m_out = 1;
    if (x->m_out > MAX_SPEAKERS) x->m_out = MAX_SPEAKERS;
    
    x->x_outvec = NULL;

    for(int i=1; i<x->n_in; i++) {
        signalinlet_new(&x->x_obj, x->sources[i].pos.x); 
    }
    
    x->x_out = outlet_new(&x->x_obj, &s_signal);
    
    for(int i=0; i<x->n_in; i++) {
        x->sources[i].pos.x = 0;
        x->sources[i].pos.y = 1; 
        x->sources[i].pos.z = 0;
    }
    
    return (void *)x;
}

static void ambi_free(t_ambi *x) {
    if (x->x_outvec) {
    }
}

void ambi_setup(void) {
    ambi_class = class_new(gensym("ambi"),
        (t_newmethod)ambi_new,
        (t_method)ambi_free,
        sizeof(t_ambi),
        CLASS_DEFAULT | CLASS_MULTICHANNEL, 
        A_GIMME, 0); 
    
    CLASS_MAINSIGNALIN(ambi_class, t_ambi, f_dummy);
    class_addmethod(ambi_class, (t_method)ambi_dsp, gensym("dsp"), A_CANT, 0);
    class_addanything(ambi_class, ambi_anything);
}
