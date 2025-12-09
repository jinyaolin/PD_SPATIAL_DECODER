#include "m_pd.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

#define MAX_SOURCES 64
#define MAX_SPEAKERS 64
#define MAX_TRIANGLES 128
#define SMOOTH_COEFF 0.002f
#define PI 3.14159265359f

static t_class *vbap_class;

typedef struct _vec3 {
    t_float x;
    t_float y;
    t_float z;
} t_vec3;

typedef struct _vbap_speaker {
    t_vec3 pos;       // normalized position
    t_int active;
} t_vbap_speaker;

typedef struct _vbap_source {
    t_vec3 pos;
    t_float gains[MAX_SPEAKERS];  // target gains
    t_float current_gains[MAX_SPEAKERS]; // smoothed gains
    int active_triangle[3]; // indices of speakers in current triangle
} t_vbap_source;

typedef struct _triangle {
    int s1; // Speaker index 1
    int s2; // Speaker index 2
    int s3; // Speaker index 3
    t_float inv_mx[3][3]; 
    t_int active;
} t_triangle;

typedef struct _vbap {
    t_object x_obj;
    t_int n_in;
    t_int m_out; // Number of speakers (outputs)
    
    t_outlet *x_out; // Single Multichannel Outlet

    t_vbap_source sources[MAX_SOURCES];
    t_vbap_speaker speakers[MAX_SPEAKERS];
    t_triangle triangles[MAX_TRIANGLES];
    t_int n_triangles;
    
    t_sample   *x_outvec; // internal buffer for summing
    t_sample   *input_vecs[MAX_SOURCES]; // input pointers for perform
    
    t_float f_dummy;
} t_vbap;

// -------------------------------------------------------------------------
// Vector Math Helpers
// -------------------------------------------------------------------------
static void vec3_set(t_vec3 *v, float x, float y, float z) {
    v->x = x; v->y = y; v->z = z;
}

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

static t_vec3 vec3_cross(t_vec3 a, t_vec3 b) {
    t_vec3 r;
    r.x = a.y * b.z - a.z * b.y;
    r.y = a.z * b.x - a.x * b.z;
    r.z = a.x * b.y - a.y * b.x;
    return r;
}

static t_vec3 vec3_sub(t_vec3 a, t_vec3 b) {
    t_vec3 r;
    r.x = a.x - b.x;
    r.y = a.y - b.y;
    r.z = a.z - b.z;
    return r;
}

// Invert 3x3 matrix
static void invert_matrix3x3(t_float m[3][3], t_float inv[3][3]) {
    float det = m[0][0] * (m[1][1] * m[2][2] - m[2][1] * m[1][2]) -
                m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);

    if (fabsf(det) < 0.00001f) {
        memset(inv, 0, 9 * sizeof(float)); 
        return;
    }

    float invDet = 1.0f / det;

    inv[0][0] = (m[1][1] * m[2][2] - m[2][1] * m[1][2]) * invDet;
    inv[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * invDet;
    inv[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * invDet;

    inv[1][0] = (m[1][2] * m[2][0] - m[1][0] * m[2][2]) * invDet;
    inv[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * invDet;
    inv[1][2] = (m[1][0] * m[0][2] - m[0][0] * m[1][2]) * invDet;

    inv[2][0] = (m[1][0] * m[2][1] - m[2][0] * m[1][1]) * invDet;
    inv[2][1] = (m[2][0] * m[0][1] - m[0][0] * m[2][1]) * invDet;
    inv[2][2] = (m[0][0] * m[1][1] - m[1][0] * m[0][1]) * invDet;
}

// -------------------------------------------------------------------------
// Core VBAP Logic
// -------------------------------------------------------------------------

static void vbap_update_triangulation(t_vbap *x) {
    x->n_triangles = 0;
    int n_spk = 0;
    int map[MAX_SPEAKERS];

    // Collect active speakers
    for(int i=0; i<x->m_out; i++) {
        if (x->speakers[i].active) {
            map[n_spk++] = i;
        }
    }

    if (n_spk < 3) return; 

    // Brute Force Convex Hull on Sphere
    for(int i=0; i<n_spk; i++) {
        for(int j=i+1; j<n_spk; j++) {
            for(int k=j+1; k<n_spk; k++) {
                int s1 = map[i];
                int s2 = map[j];
                int s3 = map[k];
                
                t_vec3 v1 = x->speakers[s1].pos;
                t_vec3 v2 = x->speakers[s2].pos;
                t_vec3 v3 = x->speakers[s3].pos;

                t_vec3 normal = vec3_cross(vec3_sub(v2, v1), vec3_sub(v3, v1));
                float len = sqrtf(vec3_dot(normal, normal));
                if (len < 0.0001f) continue; // Degenerate

                // Check all other points
                int valid_pos = 1;
                int valid_neg = 1;

                for(int m=0; m<n_spk; m++) {
                    if (m==i || m==j || m==k) continue;
                    int sm = map[m];
                    float d = vec3_dot(vec3_sub(x->speakers[sm].pos, v1), normal);
                    if (d > 0.001f) valid_neg = 0;
                    if (d < -0.001f) valid_pos = 0;
                }

                if (valid_pos || valid_neg) {
                    if (x->n_triangles < MAX_TRIANGLES) {
                        t_triangle *t = &x->triangles[x->n_triangles];
                        t->s1 = s1; t->s2 = s2; t->s3 = s3;
                        t->active = 1;
                        
                        // Compute Inverse Matrix
                        // L = [v1 v2 v3]
                        t_float m[3][3];
                        m[0][0] = v1.x; m[1][0] = v2.x; m[2][0] = v3.x;
                        m[0][1] = v1.y; m[1][1] = v2.y; m[2][1] = v3.y;
                        m[0][2] = v1.z; m[1][2] = v2.z; m[2][2] = v3.z;
                        
                        invert_matrix3x3(m, t->inv_mx);
                        
                        x->n_triangles++;
                    }
                }
            }
        }
    }
}

static void vbap_calculate_gains(t_vbap *x, int source_idx) {
    t_vbap_source *src = &x->sources[source_idx];
    t_vec3 p = src->pos;
    
    // Reset gains
    memset(src->gains, 0, sizeof(t_float)*MAX_SPEAKERS);
    
    // Find triangle
    t_triangle *best_tri = NULL;
    float best_g[3];
    // float min_neg = -99999.0f; // Track "least bad" triangle if none perfect

    for(int i=0; i<x->n_triangles; i++) {
        t_triangle *t = &x->triangles[i];
        
        // g = p * L^-1
        // p is 1x3, L^-1 is 3x3. Result 1x3.
        float g1 = p.x * t->inv_mx[0][0] + p.y * t->inv_mx[1][0] + p.z * t->inv_mx[2][0];
        float g2 = p.x * t->inv_mx[0][1] + p.y * t->inv_mx[1][1] + p.z * t->inv_mx[2][1];
        float g3 = p.x * t->inv_mx[0][2] + p.y * t->inv_mx[1][2] + p.z * t->inv_mx[2][2];
        
        // Ideal case: all positive
        if (g1 >= -0.001f && g2 >= -0.001f && g3 >= -0.001f) {
            best_tri = t;
            best_g[0] = g1 > 0 ? g1 : 0;
            best_g[1] = g2 > 0 ? g2 : 0;
            best_g[2] = g3 > 0 ? g3 : 0;
            break; 
        }
    }
    
    // If found
    if (best_tri) {
        float sum = sqrtf(best_g[0]*best_g[0] + best_g[1]*best_g[1] + best_g[2]*best_g[2]);
        if (sum > 0.0001f) {
            src->gains[best_tri->s1] = best_g[0] / sum;
            src->gains[best_tri->s2] = best_g[1] / sum;
            src->gains[best_tri->s3] = best_g[2] / sum;
        }
    } else {
        // Fallback: Simplest is nearest speaker
        // Or leave silent (0 gains)
    }
}

// -------------------------------------------------------------------------
// DSP
// -------------------------------------------------------------------------
static t_int *vbap_perform(t_int *w) {
    t_vbap *x = (t_vbap *)(w[1]);
    int n = (int)(w[2]);
    t_sample **in_vecs = (t_sample **)(w[3]);
    t_sample *out = (t_sample *)(w[4]); // Output of outlet
    
    // Zero out the output buffer
    memset(out, 0, n * x->m_out * sizeof(t_sample));
    
    // For each source
    for(int s=0; s<x->n_in; s++) {
        t_sample *in = in_vecs[s];
        t_vbap_source *src = &x->sources[s];
        
        // For each sample
        for(int k=0; k<n; k++) {
            t_sample signal = in[k];
            
            // Mix to speakers
            for(int i=0; i<x->m_out; i++) {
                // Smooth gain
                src->current_gains[i] += (src->gains[i] - src->current_gains[i]) * SMOOTH_COEFF;
                // Accumulate to output (interleaved? No, Pd multichannel is usually block-based?)
                // Wait, signal_setmultiout: output is a SINGLE vector of size (n * nchans) ?
                // Usually it's consecutive blocks: [block ch1][block ch2]...
                // Yes, standard Pd multichannel layout is non-interleaved blocks.
                
                out[i * n + k] += signal * src->current_gains[i];
            }
        }
    }
    
    return (w + 5);
}

static void vbap_dsp(t_vbap *x, t_signal **sp) {
    // Configure single outlet for multichannel
    signal_setmultiout(&sp[x->n_in], x->m_out);
    
    // Prepare input vectors array
    // We cannot pass sp directly as it contains input and output signals mixed?
    // sp[0]..sp[n_in-1] are inputs.
    // sp[n_in] is output.
    
    // We need an array of input pointers valid during perform.
    // This is tricky with dsp_add. We usually pass a struct or use dsp_addv.
    // We will allocate a temporary array of pointers for inputs.
    // But perform runs later. The array must persist? 
    // No, standard way is to copy pointers into a reusable buffer in x, or use dsp_addv to pass them as arguments?
    // But number of inputs is variable.
    
    // We will assume a max number of inputs and store pointers in x? 
    // Or just re-allocate x->input_vecs?
    // x->input_vecs is allocated in new.
    
    for(int i=0; i<x->n_in; i++) {
        x->input_vecs[i] = sp[i]->s_vec;
    }
    // Output pointer
    t_sample *out = sp[x->n_in]->s_vec;
    
    int n = sp[0]->s_n;
    
    dsp_add(vbap_perform, 4, x, n, x->input_vecs, out);
}

// -------------------------------------------------------------------------
// Messages
// -------------------------------------------------------------------------
static void vbap_anything(t_vbap *x, t_symbol *s, int argc, t_atom *argv) {
    const char *sel = s->s_name;
    
    // /obj/N
    if (strncmp(sel, "/obj/", 5) == 0) {
        int idx = atoi(sel + 5);
        if (idx >= 1 && idx <= x->n_in && argc >= 3) {
             t_float px = atom_getfloat(argv);
             t_float py = atom_getfloat(argv+1);
             t_float pz = atom_getfloat(argv+2);
             
             t_vec3 v = {px, py, pz};
             vec3_normalize(&v);
             x->sources[idx-1].pos = v;
             vbap_calculate_gains(x, idx-1);
        }
    }
    // /speaker/M
    else if (strncmp(sel, "/speaker/", 9) == 0) {
        int idx = atoi(sel + 9);
        if (idx >= 1 && idx <= x->m_out && argc >= 3) {
             t_float px = atom_getfloat(argv);
             t_float py = atom_getfloat(argv+1);
             t_float pz = atom_getfloat(argv+2);
             
             t_vec3 v = {px, py, pz};
             vec3_normalize(&v); // Speakers must be on unit sphere
             x->speakers[idx-1].pos = v;
             x->speakers[idx-1].active = 1;
             
             vbap_update_triangulation(x);
             
             // Recalc all sources
             for(int i=0; i<x->n_in; i++) {
                 vbap_calculate_gains(x, i);
             }
             post("vbap: set speaker %d: %.2f %.2f %.2f", idx, px, py, pz);
        }
    }
}

// -------------------------------------------------------------------------
// Construction
// -------------------------------------------------------------------------
static void *vbap_new(t_symbol *s, int argc, t_atom *argv) {
    (void)s;
    t_vbap *x = (t_vbap *)pd_new(vbap_class);
    // Zero-init (preserve header)
    memset(((char *)x) + sizeof(t_object), 0, sizeof(t_vbap) - sizeof(t_object));
    
    x->n_in = 1;
    x->m_out = 2;
    
    if (argc >= 1) x->n_in = atom_getint(argv);
    if (argc >= 2) x->m_out = atom_getint(argv+1);
    
    if (x->n_in < 1) x->n_in = 1;
    if (x->n_in > MAX_SOURCES) x->n_in = MAX_SOURCES;
    if (x->m_out < 1) x->m_out = 1;
    if (x->m_out > MAX_SPEAKERS) x->m_out = MAX_SPEAKERS;
    
    // Alloc pointer arrays (internal helper)
    // We only need input_vecs storage.
    // We can cast `x_outvec` pointer from signal.
    
    // We use flexible array in struct? No, defined max.
    // Defining pointer array dynamically.
    x->x_outvec = NULL; // unused, we use signal vec directly

    // Allocate internal input pointer array (for passing to perform)
    // Actually we stored safe inputs in new? No.
    // In dsp method we assign them.
    // But struct needs to hold them?
    // We added `t_sample **input_vecs` to struct? 
    // Wait, the replaced code missed `input_vecs` definition in struct.
    // Let's add it back implicitly? No, C requires definition.
    // I will add it to struct definition above if missing.
    // Oops, I removed it from struct definition in this replacement!
    // I must add it.
    
    // RE-ADDING to struct definition in this file content.
    // (See struct above: t_sample *x_outvec; but no input_vecs)
    // Fixing struct definition... (see updated struct below)
    
    // Inlets
    for(int i=1; i<x->n_in; i++) {
        signalinlet_new(&x->x_obj, x->sources[i].pos.x); 
    }
    
    // Single Multichannel Outlet
    x->x_out = outlet_new(&x->x_obj, &s_signal);
    
    // Init state
    for(int i=0; i<x->n_in; i++) {
        x->sources[i].pos.x = 0;
        x->sources[i].pos.y = 1; // Front default
        x->sources[i].pos.z = 0;
    }
    
    return (void *)x;
}

static void vbap_free(t_vbap *x) {
    if (x->x_outvec) {
        // free if alloc
    }
    // free inputs array if alloc
}

void vbap_setup(void) {
    vbap_class = class_new(gensym("vbap"),
        (t_newmethod)vbap_new,
        (t_method)vbap_free,
        sizeof(t_vbap),
        CLASS_DEFAULT | CLASS_MULTICHANNEL, // Enable Multichannel
        A_GIMME, 0); 
    
    CLASS_MAINSIGNALIN(vbap_class, t_vbap, f_dummy);
    class_addmethod(vbap_class, (t_method)vbap_dsp, gensym("dsp"), A_CANT, 0);
    class_addanything(vbap_class, vbap_anything);
}
