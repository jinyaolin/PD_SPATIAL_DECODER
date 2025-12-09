#include "m_pd.h"
#include "g_canvas.h"
#include <stdio.h>
#include <string.h>

#define DEFAULT_N_KEYS 24
#define KEY_WIDTH 20
#define KEY_HEIGHT 80
#define BLACK_KEY_HEIGHT 50
#define BLACK_KEY_WIDTH 13

// start center at C5 (72)
// n keys. 
// e.g. 24 keys. center 12. 
// start = 72 - 12 = 60 (C4).


static t_class *midikeyboard_class;
static t_widgetbehavior midikeyboard_widgetbehavior;

typedef struct _midikeyboard {
    t_object x_obj;
    t_glist *glist;
    int n_keys;
    int width;
    int height;
    int *key_states; // 0=off, 1=on, 2=sustained (held by shift)
    int start_note;
    t_outlet *x_out_note;
    t_outlet *x_out_vel;
    int shift_down;     // Track shift state
    int last_mouse_key; // Track dragging
    t_symbol *bind_sym;
} t_midikeyboard;

// Forward decl
static void midikeyboard_update_key(t_midikeyboard *x, int i);

// -------------------------------------------------------------------------
// Helpers
// -------------------------------------------------------------------------
static int is_black(int note) {
    int n = note % 12;
    return (n==1 || n==3 || n==6 || n==8 || n==10);
}

static void midikeyboard_get_rect(t_gobj *z, t_glist *glist, int *xp1, int *yp1, int *xp2, int *yp2) {
    t_midikeyboard *x = (t_midikeyboard *)z;
    int x1 = text_xpix(&x->x_obj, glist);
    int y1 = text_ypix(&x->x_obj, glist);
    *xp1 = x1;
    *yp1 = y1;
    *xp2 = x1 + x->width;
    *yp2 = y1 + x->height;
}

static void midikeyboard_displace(t_gobj *z, t_glist *glist, int dx, int dy) {
    t_midikeyboard *x = (t_midikeyboard *)z;
    x->x_obj.te_xpix += dx;
    x->x_obj.te_ypix += dy;
    sys_vgui(".x%lx.c move %lx %d %d\n", glist_getcanvas(glist), x, dx, dy);
    canvas_fixlinesfor(glist, (t_text *)x);
}

static void midikeyboard_select(t_gobj *z, t_glist *glist, int state) {
    t_midikeyboard *x = (t_midikeyboard *)z;
    sys_vgui(".x%lx.c itemconfigure %lxBASE -outline %s\n", 
        glist_getcanvas(glist), x, state ? "blue" : "black");
}

static void midikeyboard_delete(t_gobj *z, t_glist *glist) {
    t_text *x = (t_text *)z;
    canvas_deletelinesfor(glist, x);
    sys_vgui(".x%lx.c delete %lx\n", glist_getcanvas(glist), x);
}

// Map key index to pixel rectangle
// Returns 1 if black, 0 if white. Sets rect coords relative to obj.
static int get_key_rect(t_midikeyboard *x, int key_idx, int *rx1, int *ry1, int *rx2, int *ry2) {
    int note = x->start_note + key_idx;
    int is_blk = is_black(note);
    
    // Find "White key index" up to this point
    int w_idx = 0;
    for(int i=0; i<key_idx; i++) {
        if (!is_black(x->start_note + i)) w_idx++;
    }
    
    // For hit detection and drawing, standard piano layout:
    // White keys are contiguous tiles.
    // Black keys are overlaid.
    // C=0, C#=offset...
    
    if (!is_blk) {
        *rx1 = w_idx * KEY_WIDTH;
        *ry1 = 0;
        *rx2 = *rx1 + KEY_WIDTH;
        *ry2 = KEY_HEIGHT;
        return 0;
    } else {
        // Black key. Centered on the line after the previous white key?
        // If note is C#(1), it's after C(0). w_idx is 1. C is at (0*W). Line is (1*W).
        // Center at 1*W.
        // Wait, w_idx counts previous white keys.
        // If key_idx points to C#, the previous note was C. w_idx=1.
        // C ends at w_idx * KEY_WIDTH.
        // Center of black key should be at w_idx * KEY_WIDTH.
        int center_x = w_idx * KEY_WIDTH;
        *rx1 = center_x - (BLACK_KEY_WIDTH/2);
        *ry1 = 0;
        *rx2 = center_x + (BLACK_KEY_WIDTH/2);
        *ry2 = BLACK_KEY_HEIGHT;
        return 1;
    }
}

static void midikeyboard_draw(t_midikeyboard *x, t_glist *glist) {
    t_canvas *canvas = glist_getcanvas(glist);
    int x1 = text_xpix(&x->x_obj, glist);
    int y1 = text_ypix(&x->x_obj, glist);
    
    sys_vgui(".x%lx.c delete %lx\n", canvas, x);
    
    // Background Frame
    sys_vgui(".x%lx.c create rectangle %d %d %d %d -tags {%lx %lxBASE} -width 1\n",
             canvas, x1, y1, x1 + x->width, y1 + x->height, x, x);
             
    // Draw Whites
    for (int i=0; i<x->n_keys; i++) {
        int r1, r2, r3, r4;
        if (get_key_rect(x, i, &r1, &r2, &r3, &r4) == 0) {
            int state = x->key_states[i];
            char *color = state ? "red" : "white";
            sys_vgui(".x%lx.c create rectangle %d %d %d %d -tags {%lx %lxKEY%d} -fill %s -outline black\n",
                     canvas, x1+r1, y1+r2, x1+r3, y1+r4, x, x, i, color);
        }
    }
    
    // Draw Blacks
    for (int i=0; i<x->n_keys; i++) {
        int r1, r2, r3, r4;
        if (get_key_rect(x, i, &r1, &r2, &r3, &r4) == 1) {
            int state = x->key_states[i];
            char *color = state ? "red" : "black";
            sys_vgui(".x%lx.c create rectangle %d %d %d %d -tags {%lx %lxKEY%d} -fill %s -outline black\n",
                     canvas, x1+r1, y1+r2, x1+r3, y1+r4, x, x, i, color);
        }
    }
    
    // Bindings
    
    // Bind Shift Release (Global/Window level?)
    // This is tricky. If we bind to .x%lx.c, it works if canvas has focus.
    // Use "+" to append to existing bindings to avoid crashing Pd's default handling.
    
    // Actually, do not bind Motion here. We use glist_grab.
    // sys_vgui("bind .x%lx.c <B1-Motion> {pdsend \"%s motion %%x %%y\"}\n", canvas, x->bind_sym->s_name);
}

static void midikeyboard_update_key(t_midikeyboard *x, int i) {
    if (!glist_isvisible(x->glist)) return;
    t_canvas *canvas = glist_getcanvas(x->glist);
    int state = x->key_states[i];
    int is_blk = is_black(x->start_note + i);
    char *color = state ? "red" : (is_blk ? "black" : "white");
    sys_vgui(".x%lx.c itemconfigure %lxKEY%d -fill %s\n", canvas, x, i, color);
}


static void midikeyboard_vis(t_gobj *z, t_glist *glist, int vis) {
    t_midikeyboard *x = (t_midikeyboard *)z;
    if (vis) {
        midikeyboard_draw(x, glist);
    } else {
        sys_vgui(".x%lx.c delete %lx\n", glist_getcanvas(glist), x);
    }
}


// -------------------------------------------------------------------------
// Mouse Interaction
// -------------------------------------------------------------------------

static int get_clicked_key(t_midikeyboard *x, int xpix, int ypix) {
    int rel_x = xpix - text_xpix(&x->x_obj, x->glist);
    int rel_y = ypix - text_ypix(&x->x_obj, x->glist);
    
    // Check Black Keys First (on top)
    for(int i=0; i<x->n_keys; i++) {
        int r1, r2, r3, r4;
        if (get_key_rect(x, i, &r1, &r2, &r3, &r4) == 1) {
            if (rel_x >= r1 && rel_x <= r3 && rel_y >= r2 && rel_y <= r4) return i;
        }
    }
    // Check White Keys
    for(int i=0; i<x->n_keys; i++) {
        int r1, r2, r3, r4;
        if (get_key_rect(x, i, &r1, &r2, &r3, &r4) == 0) {
            if (rel_x >= r1 && rel_x <= r3 && rel_y >= r2 && rel_y <= r4) return i;
        }
    }
    return -1;
}

// -------------------------------------------------------------------------
// Interaction Methods
// -------------------------------------------------------------------------

static void midikeyboard_mousedrag(t_midikeyboard *x, t_floatarg dx, t_floatarg dy) {
    // glist_grab calls this with Delta X/Y.
    // We can't rely on it for absolute position unless we track it.
    // BUT! We can't simply track accumulation because of float errors and limits.
    // HOWEVER, `midikeyboard_click` sets us up.
    
    // Alternative: We don't use this delta.
    // We use Tcl to get pointer position? No, slow.
    
    // Let's use the Tcl binding approach for Motion BUT use `+` to be safe?
    // No, <B1-Motion> is heavy.
    
    // What if we just calculate the new key based on dx/dy accumulation?
    // It is risky.
    
    // Better: In Click, we record the mouse start position?
    // Pd doesn't pass start pos to drag.
    
    // Let's try "Unsafe" Tcl binding only during click?
    // Click -> Bind Motion -> Drag -> Release -> Unbind Motion.
    // But we MUST use "+" ? No, if we want to override dragging behavior we might NOT use "+".
    // But overriding killed it last time.
    
    // Wait. Why did it crash? 
    // Maybe `sys_vgui` inside `perform`? No.
    // Maybe invalid `x` pointer? No.
    
    // Let's try `glist_grab` and cheat:
    // We assume the user is moving relatively?
    // Or we use `glist_getcanvas` + `sys_vgui` query?
    
    // Let's stick to the Tcl Motion binding but REMOVE it from `draw` and only add it in `click`?
    // And remove it in `release`.
    // And use `+`?
    // If we use `+`, Pd also handles motion (dragging the object?).
    // We want to suppress object dragging.
    // So we DON'T want `+`. We want to replace it.
    // But replacing it crashed.
    
    // Maybe the crash was because I bound it PERMANENTLY in `draw`?
    // And confused Pd's edit mode?
    
    // SOLUTION: Use `glist_grab` but ignore dx/dy.
    // Instead, in `mousedrag`, ask Tcl for the pointer coordinates?
    // `winfo pointerxy .x%lx.c`? 
    // This is valid but slow?
    // `sys_vgui` is one way. We can't get return value easily in C.
    
    // Let's go back to Motion Binding but make it locally scoped?
    // No, binding is widget wide.
    
    // What if we don't bind Motion on Canvas, but on the TAG?
    // `bind %lxBASE <B1-Motion> ...`
    // This works if mouse is OVER the object.
    // If mouse goes outside, it stops.
    // For a piano, dragging outside is common?
    // Maybe acceptable limitation?
    
    // Let's try binding to the TAGs.
    // Tags: `%lxBASE` and `%lxKEY%d`.
} 

static void midikeyboard_motion_from_tcl(t_midikeyboard *x, t_floatarg fx, t_floatarg fy) {
    int xpix = (int)fx;
    int ypix = (int)fy;
    
    int key = get_clicked_key(x, xpix, ypix);
    if (key != -1 && key != x->last_mouse_key) {
        if (x->last_mouse_key != -1) {
             if (x->key_states[x->last_mouse_key] == 1) { 
                 x->key_states[x->last_mouse_key] = 0;
                 midikeyboard_update_key(x, x->last_mouse_key);
                 outlet_float(x->x_out_vel, 0);
                 outlet_float(x->x_out_note, x->start_note + x->last_mouse_key);
             }
        }
        
        x->last_mouse_key = key;
        
        if (x->key_states[key] == 0) {
             x->key_states[key] = (x->shift_down) ? 2 : 1;
             midikeyboard_update_key(x, key);
             outlet_float(x->x_out_vel, 127);
             outlet_float(x->x_out_note, x->start_note + key);
        }
    }
}

static void midikeyboard_release(t_midikeyboard *x) {
    // Unbind Motion and Release
    t_canvas *canvas = glist_getcanvas(x->glist);
    sys_vgui("bind .x%lx.c <B1-Motion> {}\n", canvas);
    sys_vgui("bind .x%lx.c <ButtonRelease-1> {}\n", canvas);
    
    // Standard Release Logic
    if (x->last_mouse_key != -1) {
        if (x->key_states[x->last_mouse_key] == 1) { 
             x->key_states[x->last_mouse_key] = 0;
             midikeyboard_update_key(x, x->last_mouse_key);
             outlet_float(x->x_out_vel, 0);
             outlet_float(x->x_out_note, x->start_note + x->last_mouse_key);
        }
        x->last_mouse_key = -1;
    }
}

static void midikeyboard_shift_up(t_midikeyboard *x) {
    x->shift_down = 0;
    for(int i=0; i<x->n_keys; i++) {
        if (x->key_states[i] == 2) {
            x->key_states[i] = 0;
            midikeyboard_update_key(x, i);
            outlet_float(x->x_out_vel, 0);
            outlet_float(x->x_out_note, x->start_note + i);
        }
    }
}

static int midikeyboard_click(t_gobj *z, t_glist *glist, int xpix, int ypix, int shift, int alt, int dbl, int doit) {
    t_midikeyboard *x = (t_midikeyboard *)z;
    x->glist = glist;
    
    if (doit) {
        t_canvas *canvas = glist_getcanvas(glist);
        
        // Bind Motion and Release ONLY when clicked
        // This effectively "grabs" the input.
        // We overwrite default behavior, which is fine because we are interacting with OUR object.
        // When release happens, we restore (unbind) so normal Pd behavior returns (like marquee selection).
        sys_vgui("bind .x%lx.c <B1-Motion> {pdsend \"%s motion %%x %%y\"}\n", canvas, x->bind_sym->s_name);
        sys_vgui("bind .x%lx.c <ButtonRelease-1> {pdsend \"%s release\"}\n", canvas, x->bind_sym->s_name);
        
        // Also bind Shift Release globally/canvas
        sys_vgui("bind .x%lx.c <KeyRelease-Shift_L> {pdsend \"%s shift_up\"}\n", canvas, x->bind_sym->s_name);
        sys_vgui("bind .x%lx.c <KeyRelease-Shift_R> {pdsend \"%s shift_up\"}\n", canvas, x->bind_sym->s_name);

        int key = get_clicked_key(x, xpix, ypix);
        if (key >= 0) {
            x->shift_down = shift;
            x->last_mouse_key = key;
            
            if (x->key_states[key] == 0) {
                x->key_states[key] = shift ? 2 : 1;
                midikeyboard_update_key(x, key);
                outlet_float(x->x_out_vel, 127);
                outlet_float(x->x_out_note, x->start_note + key);
            }
        }
        return (1);
    }
    return (1);
}

// -------------------------------------------------------------------------
// Constructor / Destructor
// -------------------------------------------------------------------------
static void midikeyboard_free(t_midikeyboard *x) {
    if(x->key_states) freebytes(x->key_states, x->n_keys * sizeof(int));
    pd_unbind(&x->x_obj.ob_pd, x->bind_sym);
}

static void *midikeyboard_new(t_floatarg f) {
    t_midikeyboard *x = (t_midikeyboard *)pd_new(midikeyboard_class);
    x->n_keys = (int)f;
    if (x->n_keys < 12) x->n_keys = DEFAULT_N_KEYS;
    
    // Create unique bind symbol
    char buf[50];
    sprintf(buf, "midikeyboard%lx", (unsigned long)x);
    x->bind_sym = gensym(buf);
    pd_bind(&x->x_obj.ob_pd, x->bind_sym);
    
    // Calculate stats
    int n_white = 0;
    int start = 60; // Default C4
    x->start_note = start;
    
    for(int i=0; i<x->n_keys; i++) {
        if(!is_black(x->start_note + i)) n_white++;
    }
    
    x->width = n_white * KEY_WIDTH;
    x->height = KEY_HEIGHT;
    x->key_states = (int *)getbytes(x->n_keys * sizeof(int));
    memset(x->key_states, 0, x->n_keys * sizeof(int));
    x->last_mouse_key = -1;
    x->shift_down = 0;
    
    x->x_out_note = outlet_new(&x->x_obj, &s_float);
    x->x_out_vel = outlet_new(&x->x_obj, &s_float);
    
    return (void *)x;
}

void midikeyboard_setup(void) {
    midikeyboard_class = class_new(gensym("midikeyboard"),
        (t_newmethod)midikeyboard_new,
        (t_method)midikeyboard_free,
        sizeof(t_midikeyboard),
        CLASS_DEFAULT,
        A_DEFFLOAT, 0);
        
    midikeyboard_widgetbehavior.w_getrectfn = midikeyboard_get_rect;
    midikeyboard_widgetbehavior.w_displacefn = midikeyboard_displace;
    midikeyboard_widgetbehavior.w_selectfn = midikeyboard_select;
    midikeyboard_widgetbehavior.w_activatefn = NULL;
    midikeyboard_widgetbehavior.w_deletefn = midikeyboard_delete;
    midikeyboard_widgetbehavior.w_visfn = midikeyboard_vis;
    midikeyboard_widgetbehavior.w_clickfn = midikeyboard_click;
    
    class_setwidget(midikeyboard_class, &midikeyboard_widgetbehavior);
    
    class_addmethod(midikeyboard_class, (t_method)midikeyboard_release, gensym("release"), 0);
    class_addmethod(midikeyboard_class, (t_method)midikeyboard_shift_up, gensym("shift_up"), 0);
    class_addmethod(midikeyboard_class, (t_method)midikeyboard_motion_from_tcl, gensym("motion"), A_DEFFLOAT, A_DEFFLOAT, 0);
}
