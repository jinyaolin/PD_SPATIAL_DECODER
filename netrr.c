#include "m_pd.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netinet/tcp.h>
#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <errno.h>

#define RINGBUF_SIZE 16384

static t_class *netrr_class;

typedef struct _netrr {
    t_object x_obj;
    t_float x_f;
    int sockfd;
    int connected;
    struct sockaddr_in serv_addr;
    
    // Ring Buffer to buffer incoming TCP stream
    t_sample ringbuf[RINGBUF_SIZE];
    int head; // Write index (Network writes here)
    int tail; // Read index (Audio reads from here)
    int stored; // Number of samples currently stored
} t_netrr;

static t_int *netrr_perform(t_int *w) {
    t_netrr *x = (t_netrr *)(w[1]);
    t_sample *out = (t_sample *)(w[2]);
    int n = (int)(w[3]); // Block size (usually 64)

    // 1. NETWORK READ: Try to fill ring buffer from socket
    if (x->connected && x->sockfd >= 0) {
        // Calculate available space to write in the Ring Buffer
        int space_total = RINGBUF_SIZE - x->stored;
        
        if (space_total > 0) {
            // Write to the linear segment available at 'head'
            int space_at_head = RINGBUF_SIZE - x->head;
            int to_read_samples = (space_total < space_at_head) ? space_total : space_at_head;
            int to_read_bytes = to_read_samples * sizeof(t_sample);
            
            ssize_t recvd = recv(x->sockfd, &x->ringbuf[x->head], to_read_bytes, 0);
            
            if (recvd > 0) {
                int samples_read = recvd / sizeof(t_sample);
                x->head = (x->head + samples_read) % RINGBUF_SIZE;
                x->stored += samples_read;
                // Note: We only do one read per DSP tick. This is usually sufficient.
            } else if (recvd == 0) {
                // Server closed connection
                post("netrr: server closed connection");
                close(x->sockfd);
                x->connected = 0;
                x->sockfd = -1;
            } else {
                 // Error or No Data
                 if (errno != EAGAIN && errno != EWOULDBLOCK) {
                     post("netrr: recv error %s", strerror(errno));
                     close(x->sockfd);
                     x->connected = 0;
                     x->sockfd = -1;
                 }
            }
        }
    }

    // 2. AUDIO OUTPUT: Read from ring buffer ONLY if we have a full block
    if (x->stored >= n) {
        // We have enough data for this block
        for (int i = 0; i < n; i++) {
            out[i] = x->ringbuf[x->tail];
            x->tail = (x->tail + 1) % RINGBUF_SIZE;
        }
        x->stored -= n;
    } else {
        // BUFFER UNDERRUN: Not enough data for a full block
        // Output silence to maintain sync
        for (int i = 0; i < n; i++) {
            out[i] = 0.0f;
        }
    }

    return (w + 4);
}

static void netrr_dsp(t_netrr *x, t_signal **sp) {
    dsp_add(netrr_perform, 3, x, sp[0]->s_vec, sp[0]->s_n);
}

static void netrr_connect(t_netrr *x) {
    if (x->connected) return;

    if ((x->sockfd = socket(AF_INET, SOCK_STREAM, 0)) < 0) {
        post("netrr: Socket creation error");
        return;
    }

    // Set non-blocking
    int flags = fcntl(x->sockfd, F_GETFL, 0);
    fcntl(x->sockfd, F_SETFL, flags | O_NONBLOCK);

    // Disable Nagle (No Delay)
    int flag = 1;
    setsockopt(x->sockfd, IPPROTO_TCP, TCP_NODELAY, (char *)&flag, sizeof(int));

    int res = connect(x->sockfd, (struct sockaddr *)&x->serv_addr, sizeof(x->serv_addr));
    
    if (res < 0) {
         if (errno == EINPROGRESS) {
             // Connection in progress (expected for non-blocking)
         } else {
             post("netrr: Connection failed");
             close(x->sockfd);
             return;
         }
    }
    
    x->connected = 1;
    post("netrr: connected");
}

static void *netrr_new(t_symbol *s, int argc, t_atom *argv) {
    t_netrr *x = (t_netrr *)pd_new(netrr_class);
    x->sockfd = -1;
    x->connected = 0;
    
    // Initialize Ring Buffer
    x->head = 0;
    x->tail = 0;
    x->stored = 0;
    memset(x->ringbuf, 0, sizeof(x->ringbuf));

    int port = 3000;
    const char *ip = "127.0.0.1";

    if (argc >= 1 && argv[0].a_type == A_SYMBOL)
        ip = atom_getsymbol(argv)->s_name;
    if (argc >= 2 && argv[1].a_type == A_FLOAT)
        port = (int)atom_getfloat(argv + 1);

    memset(&x->serv_addr, 0, sizeof(x->serv_addr));
    x->serv_addr.sin_family = AF_INET;
    x->serv_addr.sin_port = htons(port);
    
    if(inet_pton(AF_INET, ip, &x->serv_addr.sin_addr) <= 0) {
        post("netrr: Invalid address/ Address not supported");
    } else {
        netrr_connect(x);
    }
    
    outlet_new(&x->x_obj, &s_signal);

    return (void *)x;
}

static void netrr_free(t_netrr *x) {
    if (x->sockfd >= 0) close(x->sockfd);
}

void netrr_tilde_setup(void) {
    netrr_class = class_new(gensym("netrr~"),
        (t_newmethod)netrr_new,
        (t_method)netrr_free,
        sizeof(t_netrr),
        CLASS_DEFAULT,
        A_GIMME, 0);
    
    class_addmethod(netrr_class, (t_method)netrr_dsp, gensym("dsp"), A_CANT, 0);
}
