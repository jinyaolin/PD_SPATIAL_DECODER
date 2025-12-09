#include "m_pd.h"

static t_class *mycounter_class;

typedef struct _mycounter {
    t_object x_obj;
    t_int count;
    t_outlet *f_out;
} t_mycounter;

// Bang: increment count and output
void mycounter_bang(t_mycounter *x) {
    x->count++;
    outlet_float(x->f_out, x->count);
}

// Reset: reset count to 0 and output 0
void mycounter_reset(t_mycounter *x) {
    x->count = 0;
    outlet_float(x->f_out, x->count);
}

void *mycounter_new(void) {
    t_mycounter *x = (t_mycounter *)pd_new(mycounter_class);
    x->count = 0; // Initialize count to 0
    x->f_out = outlet_new(&x->x_obj, &s_float); // Create a float outlet
    return (void *)x;
}

void mycounter_setup(void) {
    mycounter_class = class_new(gensym("mycounter"),
        (t_newmethod)mycounter_new,
        0, sizeof(t_mycounter),
        CLASS_DEFAULT, 0);
    
    class_addbang(mycounter_class, mycounter_bang);
    class_addmethod(mycounter_class, (t_method)mycounter_reset, gensym("reset"), 0);
    
    post("mycounter: loaded. Bang to count, 'reset' to zero.");
}
