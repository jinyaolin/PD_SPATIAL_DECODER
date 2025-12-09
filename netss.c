#include "m_pd.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <errno.h>

static t_class *netss_class;

typedef struct _netss {
    t_object x_obj;
    t_float x_f;
    int sockfd;
    int connected;
    struct sockaddr_in serv_addr;
} t_netss;

static t_int *netss_perform(t_int *w) {
    t_netss *x = (t_netss *)(w[1]);
    t_sample *in = (t_sample *)(w[2]);
    int n = (int)(w[3]);

    if (x->connected && x->sockfd >= 0) {
        // Send the entire block as raw bytes
        // Assumption: t_sample is float (32-bit) usually
        ssize_t sent = send(x->sockfd, in, n * sizeof(t_sample), 0);
        if (sent < 0) {
            if (errno != EAGAIN && errno != EWOULDBLOCK) {
                // Connection error
                post("netss: send error %s", strerror(errno));
                close(x->sockfd);
                x->connected = 0;
                x->sockfd = -1;
            }
        }
    }

    return (w + 4);
}

static void netss_dsp(t_netss *x, t_signal **sp) {
    dsp_add(netss_perform, 3, x, sp[0]->s_vec, sp[0]->s_n);
}

#include <netinet/tcp.h>

static void netss_connect(t_netss *x) {
    if (x->connected) return;

    if ((x->sockfd = socket(AF_INET, SOCK_STREAM, 0)) < 0) {
        post("netss: Socket creation error");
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
             // Non-blocking connect, assume okay for now (simplified)
        } else {
             post("netss: Connection failed");
             close(x->sockfd);
             return;
        }
    }
    
    x->connected = 1;
    post("netss: connected");
}

static void *netss_new(t_symbol *s, int argc, t_atom *argv) {
    t_netss *x = (t_netss *)pd_new(netss_class);
    x->sockfd = -1;
    x->connected = 0;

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
        post("netss: Invalid address/ Address not supported");
    } else {
        netss_connect(x);
    }
    
    // Create signal inlet
    // Note: pd_new automatically creates one inlet? No, for dsp objects usually first one is implied or managed by dsp_add? 
    // Wait, CLASS_MAINSIGNALIN automatically creates the first signal inlet.

    return (void *)x;
}

static void netss_free(t_netss *x) {
    if (x->sockfd >= 0) close(x->sockfd);
}

void netss_tilde_setup(void) {
    netss_class = class_new(gensym("netss~"),
        (t_newmethod)netss_new,
        (t_method)netss_free,
        sizeof(t_netss),
        CLASS_DEFAULT,
        A_GIMME, 0);
    
    CLASS_MAINSIGNALIN(netss_class, t_netss, x_f);
    class_addmethod(netss_class, (t_method)netss_dsp, gensym("dsp"), A_CANT, 0);
}
