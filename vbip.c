#include "m_pd.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

#define MAX_SOURCES 64
#define MAX_SPEAKERS 64
#define MAX_TRIANGLES 128
#define SMOOTH_COEFF 0.002f
#define PI 3.14159265359f

static t_class *vbip_class;

typedef struct _vec3 {
    t_float x;
    t_float y;
    t_float z;
} t_vec3;

typedef struct _vbip_speaker {
    t_vec3 pos;       // normalized position
    t_int active;
} t_vbip_speaker;

typedef struct _vbip_source {
    t_vec3 pos;
    t_float gains[MAX_SPEAKERS];  // target gains
    t_float current_gains[MAX_SPEAKERS]; // smoothed gains
    int active_triangle[3]; 
} t_vbip_source;

typedef struct _triangle {
    int s1; // Speaker index 1
    int s2; // Speaker index 2
    int s3; // Speaker index 3
    t_float inv_mx[3][3]; 
    t_int active;
} t_triangle;

typedef struct _vbip {
    t_object x_obj;
    t_int n_in;
    t_int m_out; 
    
    t_outlet *x_out; 

    t_vbip_source sources[MAX_SOURCES];
    t_vbip_speaker speakers[MAX_SPEAKERS];
    t_triangle triangles[MAX_TRIANGLES];
    t_int n_triangles;
    
    t_sample   *x_outvec; 
    t_sample   *input_vecs[MAX_SOURCES];
    
    t_float f_dummy;
} t_vbip;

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
// Core VBIP Logic
// -------------------------------------------------------------------------

static void vbip_update_triangulation(t_vbip *x) {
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
                if (len < 0.0001f) continue; 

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

static void vbip_calculate_gains(t_vbip *x, int source_idx) {
    t_vbip_source *src = &x->sources[source_idx];
    t_vec3 p = src->pos;
    
    memset(src->gains, 0, sizeof(t_float)*MAX_SPEAKERS);
    
    t_triangle *best_tri = NULL;
    float best_g[3];

    for(int i=0; i<x->n_triangles; i++) {
        t_triangle *t = &x->triangles[i];
        
        float g1 = p.x * t->inv_mx[0][0] + p.y * t->inv_mx[1][0] + p.z * t->inv_mx[2][0];
        float g2 = p.x * t->inv_mx[0][1] + p.y * t->inv_mx[1][1] + p.z * t->inv_mx[2][1];
        float g3 = p.x * t->inv_mx[0][2] + p.y * t->inv_mx[1][2] + p.z * t->inv_mx[2][2];
        
        // Check "inside" triangle (all positive)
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
        // [VBIP Modification]
        // VBIP uses sqrt of linear weights for intensity panning
        float w1 = sqrtf(best_g[0]);
        float w2 = sqrtf(best_g[1]);
        float w3 = sqrtf(best_g[2]);

        // Power normalization
        float sum = sqrtf(w1*w1 + w2*w2 + w3*w3);
        
        if (sum > 0.0001f) {
            src->gains[best_tri->s1] = w1 / sum;
            src->gains[best_tri->s2] = w2 / sum;
            src->gains[best_tri->s3] = w3 / sum;
        }
    }
}

// -------------------------------------------------------------------------
// DSP
// -------------------------------------------------------------------------
static t_int *vbip_perform(t_int *w) {
    t_vbip *x = (t_vbip *)(w[1]);
    int n = (int)(w[2]);
    t_sample **in_vecs = (t_sample **)(w[3]);
    t_sample *out = (t_sample *)(w[4]); 
    
    memset(out, 0, n * x->m_out * sizeof(t_sample));
    
    for(int s=0; s<x->n_in; s++) {
        t_sample *in = in_vecs[s];
        t_vbip_source *src = &x->sources[s];
        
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

static void vbip_dsp(t_vbip *x, t_signal **sp) {
    signal_setmultiout(&sp[x->n_in], x->m_out);
    
    for(int i=0; i<x->n_in; i++) {
        x->input_vecs[i] = sp[i]->s_vec;
    }
    t_sample *out = sp[x->n_in]->s_vec;
    
    int n = sp[0]->s_n;
    dsp_add(vbip_perform, 4, x, n, x->input_vecs, out);
}

// -------------------------------------------------------------------------
// Messages
// -------------------------------------------------------------------------
static void vbip_anything(t_vbip *x, t_symbol *s, int argc, t_atom *argv) {
    const char *sel = s->s_name;
    
    if (strncmp(sel, "/obj/", 5) == 0) {
        int idx = atoi(sel + 5);
        if (idx >= 1 && idx <= x->n_in && argc >= 3) {
             t_float px = atom_getfloat(argv);
             t_float py = atom_getfloat(argv+1);
             t_float pz = atom_getfloat(argv+2);
             
             t_vec3 v = {px, py, pz};
             vec3_normalize(&v);
             x->sources[idx-1].pos = v;
             vbip_calculate_gains(x, idx-1);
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
             
             vbip_update_triangulation(x);
             
             for(int i=0; i<x->n_in; i++) {
                 vbip_calculate_gains(x, i);
             }
             post("vbip: set speaker %d: %.2f %.2f %.2f", idx, px, py, pz);
        }
    }
}

// -------------------------------------------------------------------------
// Construction
// -------------------------------------------------------------------------
static void *vbip_new(t_symbol *s, int argc, t_atom *argv) {
    (void)s;
    t_vbip *x = (t_vbip *)pd_new(vbip_class);
    memset(((char *)x) + sizeof(t_object), 0, sizeof(t_vbip) - sizeof(t_object));
    
    x->n_in = 1;
    x->m_out = 2;
    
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

static void vbip_free(t_vbip *x) {
    if (x->x_outvec) {
    }
}

void vbip_setup(void) {
    vbip_class = class_new(gensym("vbip"),
        (t_newmethod)vbip_new,
        (t_method)vbip_free,
        sizeof(t_vbip),
        CLASS_DEFAULT | CLASS_MULTICHANNEL, 
        A_GIMME, 0); 
    
    CLASS_MAINSIGNALIN(vbip_class, t_vbip, f_dummy);
    class_addmethod(vbip_class, (t_method)vbip_dsp, gensym("dsp"), A_CANT, 0);
    class_addanything(vbip_class, vbip_anything);
}
