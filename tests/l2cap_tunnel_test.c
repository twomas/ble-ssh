/*
 * Tests for l2cap_tunnel.c without Bluetooth: the channels are AF_UNIX SOCK_SEQPACKET sockets,
 * which keep message boundaries and refuse to send (EAGAIN) when the other side doesn't read,
 * as an LE channel without credits does. A "central" here is a socket connected to the
 * tunnel's listening socket.
 */

// Give up on a queue that doesn't drain after 100 ms instead of 5 s.
#define L2T_DRAIN_MS 2
#define L2T_DRAIN_TRIES 50

#include "../src/l2cap_tunnel.c"

#include <linux/sockios.h>
#include <stddef.h>
#include <sys/un.h>

typedef struct {
    int accepts, connected, disconnected, writable;
    gboolean reject;          // accept returns FALSE
    gboolean echo;            // rx sends the bytes back
    gboolean close_after_rx;  // rx closes the connection
    int sndbuf;               // if set: SO_SNDBUF of the tunnel's end of each channel
    GByteArray *rx;
    GArray *rx_sizes;         // gsize per rx call
    gchar *address;
    gchar *reason;            // of the last disconnect
    L2capConn *conn;          // the last connected one, while it is open
} Rec;

static int listener_count;

static gboolean on_accept_cb(L2capTunnel *tunnel, const char *address, gpointer user_data) {
    Rec *rec = user_data;
    rec->accepts++;
    g_free(rec->address);
    rec->address = g_strdup(address);
    return !rec->reject;
}

static void on_connected_cb(L2capConn *conn, gpointer user_data) {
    Rec *rec = user_data;
    rec->connected++;
    rec->conn = conn;
    if (rec->sndbuf > 0) setsockopt(conn->ch, SOL_SOCKET, SO_SNDBUF, &rec->sndbuf, sizeof(rec->sndbuf));
    l2cap_conn_set_user_data(conn, g_strdup("per-connection data")); // freed in disconnected
}

static void on_rx_cb(L2capConn *conn, const guint8 *data, gsize len, gpointer user_data) {
    Rec *rec = user_data;
    g_byte_array_append(rec->rx, data, (guint) len);
    g_array_append_val(rec->rx_sizes, len);
    if (rec->echo) g_assert_true(l2cap_conn_send(conn, data, len));
    if (rec->close_after_rx) l2cap_conn_close(conn);
}

static void on_writable_cb(L2capConn *conn, gpointer user_data) {
    Rec *rec = user_data;
    rec->writable++;
}

static void on_disconnected_cb(L2capConn *conn, const char *reason, gpointer user_data) {
    Rec *rec = user_data;
    rec->disconnected++;
    g_free(rec->reason);
    rec->reason = g_strdup(reason);
    if (rec->conn == conn) rec->conn = NULL;
    g_free(l2cap_conn_get_user_data(conn));
}

static const L2capTunnelCallbacks callbacks = {
    .accept = on_accept_cb,
    .connected = on_connected_cb,
    .rx = on_rx_cb,
    .writable = on_writable_cb,
    .disconnected = on_disconnected_cb,
};

// On AF_UNIX, SIOCOUTQ is what the other side hasn't read yet.
static int unix_unsent(int fd) {
    int n = 0;
    return ioctl(fd, SIOCOUTQ, &n) < 0 ? 0 : n;
}

static int never_drains(int fd) {
    return 1;
}

typedef struct {
    Rec rec;
    L2capTunnel *tunnel;
    struct sockaddr_un addr;
    socklen_t addr_len;
} Fixture;

static void fixture_setup(Fixture *f, gconstpointer data) {
    memset(f, 0, sizeof(*f));
    f->rec.rx = g_byte_array_new();
    f->rec.rx_sizes = g_array_new(FALSE, FALSE, sizeof(gsize));

    const int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    g_assert_cmpint(fd, >=, 0);
    f->addr.sun_family = AF_UNIX;
    // An abstract name: nothing on disk to clean up.
    const int n = snprintf(f->addr.sun_path + 1, sizeof(f->addr.sun_path) - 1, "ble-ssh-tunnel-test-%d-%d",
                           (int) getpid(), ++listener_count);
    f->addr_len = (socklen_t) (offsetof(struct sockaddr_un, sun_path) + 1 + (size_t) n);
    g_assert_cmpint(bind(fd, (struct sockaddr *) &f->addr, f->addr_len), ==, 0);
    g_assert_cmpint(listen(fd, 4), ==, 0);

    f->tunnel = tunnel_create(fd, 0x80, &callbacks, &f->rec);
    f->tunnel->unsent = unix_unsent;
}

static void fixture_teardown(Fixture *f, gconstpointer data) {
    l2cap_tunnel_free(f->tunnel); // disconnected for every channel still open
    g_byte_array_free(f->rec.rx, TRUE);
    g_array_free(f->rec.rx_sizes, TRUE);
    g_free(f->rec.address);
    g_free(f->rec.reason);
}

// Run the main loop until cond holds (TRUE) or ms pass (FALSE).
static gboolean spin_until(gboolean (*cond)(Rec *), Rec *rec, int ms) {
    const gint64 end = g_get_monotonic_time() + (gint64) ms * 1000;
    while (!cond(rec)) {
        if (g_get_monotonic_time() > end) return FALSE;
        if (!g_main_context_iteration(NULL, FALSE)) g_usleep(500);
    }
    return TRUE;
}

static gboolean never(Rec *rec) {
    return FALSE;
}

static void spin(int ms) {
    spin_until(never, NULL, ms);
}

static gboolean is_connected(Rec *rec) {
    return rec->connected > 0;
}

static gboolean is_disconnected(Rec *rec) {
    return rec->disconnected > 0;
}

static int connect_central(Fixture *f) {
    const int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(connect(fd, (struct sockaddr *) &f->addr, f->addr_len), ==, 0);
    g_unix_set_fd_nonblocking(fd, TRUE, NULL);
    return fd;
}

static void central_send(int fd, const char *text) {
    g_assert_cmpint(send(fd, text, strlen(text), 0), ==, (ssize_t) strlen(text));
}

// Read what the tunnel sends until want bytes (0: until EOF) arrived, EOF, or ms passed.
// Each message's size goes into sizes, if given.
static GByteArray *central_read(int fd, gsize want, int ms, gboolean *eof, GArray *sizes) {
    GByteArray *got = g_byte_array_new();
    guint8 buf[65536];
    const gint64 end = g_get_monotonic_time() + (gint64) ms * 1000;
    *eof = FALSE;
    while (g_get_monotonic_time() < end && (want == 0 || got->len < want)) {
        const ssize_t n = recv(fd, buf, sizeof(buf), MSG_DONTWAIT);
        if (n > 0) {
            g_byte_array_append(got, buf, (guint) n);
            if (sizes != NULL) {
                gsize size = (gsize) n;
                g_array_append_val(sizes, size);
            }
            continue;
        }
        if (n == 0) {
            *eof = TRUE;
            break;
        }
        if (!g_main_context_iteration(NULL, FALSE)) g_usleep(500);
    }
    return got;
}

static GByteArray *pattern(gsize len) {
    GByteArray *bytes = g_byte_array_sized_new((guint) len);
    for (gsize i = 0; i < len; i++) {
        const guint8 b = (guint8) (i * 31 + i / 251);
        g_byte_array_append(bytes, &b, 1);
    }
    return bytes;
}

static void assert_same(const GByteArray *a, const GByteArray *b) {
    g_assert_cmpuint(a->len, ==, b->len);
    g_assert_cmpint(memcmp(a->data, b->data, a->len), ==, 0);
}

// ---------------------------------------------------------------------------------------

// A channel is accepted and connected, and every message from the central is one rx call.
static void test_connect_and_rx(Fixture *f, gconstpointer data) {
    const int central = connect_central(f);
    g_assert_true(spin_until(is_connected, &f->rec, 2000));
    g_assert_cmpint(f->rec.accepts, ==, 1);
    g_assert_cmpuint(strlen(f->rec.address), ==, 17); // AA:BB:CC:DD:EE:FF
    g_assert_cmpuint(l2cap_tunnel_get_count(f->tunnel), ==, 1);
    g_assert_true(l2cap_conn_get_tunnel(f->rec.conn) == f->tunnel);
    g_assert_cmpuint(l2cap_tunnel_get_psm(f->tunnel), ==, 0x80);

    central_send(central, "hello");
    central_send(central, "world!");
    spin(100);
    g_assert_cmpuint(f->rec.rx_sizes->len, ==, 2);
    g_assert_cmpuint(g_array_index(f->rec.rx_sizes, gsize, 0), ==, 5);
    g_assert_cmpuint(g_array_index(f->rec.rx_sizes, gsize, 1), ==, 6);
    g_assert_cmpint(memcmp(f->rec.rx->data, "helloworld!", 11), ==, 0);
    close(central);
}

// accept returning FALSE closes the channel at once.
static void test_reject(Fixture *f, gconstpointer data) {
    f->rec.reject = TRUE;
    const int central = connect_central(f);
    gboolean eof;
    GByteArray *got = central_read(central, 0, 2000, &eof, NULL);
    g_assert_true(eof);
    g_assert_cmpuint(got->len, ==, 0);
    g_assert_cmpint(f->rec.accepts, ==, 1);
    g_assert_cmpint(f->rec.connected, ==, 0);
    g_assert_cmpuint(l2cap_tunnel_get_count(f->tunnel), ==, 0);
    g_byte_array_free(got, TRUE);
    close(central);
}

// Without a peer MTU (none on AF_UNIX) the tunnel uses 23; sends go out in SDUs of at most that.
static void test_sdus_fit_the_mtu(Fixture *f, gconstpointer data) {
    const int central = connect_central(f);
    g_assert_true(spin_until(is_connected, &f->rec, 2000));
    g_assert_cmpuint(l2cap_conn_get_mtu(f->rec.conn), ==, 23);

    GByteArray *sent = pattern(100);
    g_assert_true(l2cap_conn_send(f->rec.conn, sent->data, 60));
    g_assert_true(l2cap_conn_send(f->rec.conn, sent->data + 60, 40));
    GArray *sizes = g_array_new(FALSE, FALSE, sizeof(gsize));
    gboolean eof;
    GByteArray *got = central_read(central, sent->len, 2000, &eof, sizes);
    assert_same(got, sent);
    for (guint i = 0; i < sizes->len; i++) g_assert_cmpuint(g_array_index(sizes, gsize, i), <=, 23);
    g_assert_cmpuint(l2cap_conn_get_queued(f->rec.conn), ==, 0);

    g_array_free(sizes, TRUE);
    g_byte_array_free(got, TRUE);
    g_byte_array_free(sent, TRUE);
    close(central);
}

// A central that doesn't read: the queue holds the bytes, no writable; once it reads, all bytes
// arrive in order and writable comes once the queue is below the low water mark.
static void test_back_pressure(Fixture *f, gconstpointer data) {
    f->rec.sndbuf = 4096;
    l2cap_tunnel_set_water_marks(f->tunnel, 8192, 2048);
    const int central = connect_central(f);
    g_assert_true(spin_until(is_connected, &f->rec, 2000));
    L2capConn *conn = f->rec.conn;
    conn->mtu = 1024;

    GByteArray *sent = pattern(256 * 1024);
    for (guint offset = 0; offset < sent->len; offset += 1000) {
        g_assert_true(l2cap_conn_send(conn, sent->data + offset, MIN(1000, sent->len - offset)));
    }
    spin(100);
    g_assert_cmpuint(l2cap_conn_get_queued(conn), >, 8192); // the kernel took what it could
    g_assert_cmpint(f->rec.writable, ==, 0);

    gboolean eof;
    GByteArray *got = central_read(central, sent->len, 10000, &eof, NULL);
    assert_same(got, sent);
    g_assert_cmpuint(l2cap_conn_get_queued(conn), ==, 0);
    g_assert_cmpint(f->rec.writable, ==, 1);

    g_byte_array_free(got, TRUE);
    g_byte_array_free(sent, TRUE);
    close(central);
}

// l2cap_conn_close() sends everything queued, waits for the kernel to hand it over, then closes:
// the central gets all bytes and then EOF. Sends after it fail; rx stops.
static void test_close_sends_the_queue_first(Fixture *f, gconstpointer data) {
    f->rec.sndbuf = 4096;
    const int central = connect_central(f);
    g_assert_true(spin_until(is_connected, &f->rec, 2000));
    L2capConn *conn = f->rec.conn;
    conn->mtu = 1024;

    GByteArray *sent = pattern(64 * 1024);
    g_assert_true(l2cap_conn_send(conn, sent->data, sent->len));
    l2cap_conn_close(conn);
    g_assert_false(l2cap_conn_send(conn, sent->data, 10));
    l2cap_conn_close(conn); // again: nothing happens
    central_send(central, "too late");

    gboolean eof;
    GByteArray *got = central_read(central, 0, 10000, &eof, NULL);
    g_assert_true(eof);
    assert_same(got, sent);
    g_assert_true(spin_until(is_disconnected, &f->rec, 2000));
    g_assert_cmpstr(f->rec.reason, ==, "closed");
    g_assert_cmpuint(f->rec.rx->len, ==, 0);
    g_assert_cmpuint(l2cap_tunnel_get_count(f->tunnel), ==, 0);

    g_byte_array_free(got, TRUE);
    g_byte_array_free(sent, TRUE);
    close(central);
}

// If the kernel never reports its queue as sent, the close still happens, a little later.
static void test_close_gives_up_on_a_stuck_queue(Fixture *f, gconstpointer data) {
    f->tunnel->unsent = never_drains;
    const int central = connect_central(f);
    g_assert_true(spin_until(is_connected, &f->rec, 2000));
    g_assert_true(l2cap_conn_send(f->rec.conn, (const guint8 *) "bye", 3));
    l2cap_conn_close(f->rec.conn);
    g_assert_true(spin_until(is_disconnected, &f->rec, 2000));
    g_assert_cmpstr(f->rec.reason, ==, "closed, queue not drained");
    close(central);
}

static void test_central_closes(Fixture *f, gconstpointer data) {
    const int central = connect_central(f);
    g_assert_true(spin_until(is_connected, &f->rec, 2000));
    close(central);
    g_assert_true(spin_until(is_disconnected, &f->rec, 2000));
    g_assert_cmpstr(f->rec.reason, ==, "channel closed by the central");
    g_assert_null(f->rec.conn);
    g_assert_cmpuint(l2cap_tunnel_get_count(f->tunnel), ==, 0);
}

// rx may send and close: the reply still goes out, and nothing after the close reaches rx.
static void test_reply_and_close_from_rx(Fixture *f, gconstpointer data) {
    f->rec.echo = TRUE;
    f->rec.close_after_rx = TRUE;
    const int central = connect_central(f);
    g_assert_true(spin_until(is_connected, &f->rec, 2000));
    central_send(central, "ping");
    central_send(central, "pong");

    gboolean eof;
    GByteArray *got = central_read(central, 0, 5000, &eof, NULL);
    g_assert_true(eof);
    g_assert_cmpuint(got->len, ==, 4);
    g_assert_cmpint(memcmp(got->data, "ping", 4), ==, 0);
    g_assert_true(spin_until(is_disconnected, &f->rec, 2000));
    g_assert_cmpstr(f->rec.reason, ==, "closed");
    g_assert_cmpuint(f->rec.rx_sizes->len, ==, 1);

    g_byte_array_free(got, TRUE);
    close(central);
}

static gboolean two_connected(Rec *rec) {
    return rec->connected >= 2;
}

// Freeing the tunnel closes every channel, each with its disconnected callback.
static void test_free_with_open_channels(Fixture *f, gconstpointer data) {
    const int a = connect_central(f);
    const int b = connect_central(f);
    g_assert_true(spin_until(two_connected, &f->rec, 2000));
    g_assert_cmpuint(l2cap_tunnel_get_count(f->tunnel), ==, 2);

    l2cap_tunnel_free(f->tunnel);
    f->tunnel = NULL; // already freed: teardown skips it
    g_assert_cmpint(f->rec.disconnected, ==, 2);
    g_assert_cmpstr(f->rec.reason, ==, "tunnel freed");

    gboolean eof;
    GByteArray *got = central_read(a, 0, 2000, &eof, NULL);
    g_assert_true(eof);
    g_byte_array_free(got, TRUE);
    got = central_read(b, 0, 2000, &eof, NULL);
    g_assert_true(eof);
    g_byte_array_free(got, TRUE);
    close(a);
    close(b);
}

static void test_psm_range(void) {
    errno = 0;
    g_assert_null(l2cap_tunnel_new(0x10, L2CAP_TUNNEL_OPEN, &callbacks, NULL));
    g_assert_cmpint(errno, ==, EINVAL);
    errno = 0;
    g_assert_null(l2cap_tunnel_new(0x100, L2CAP_TUNNEL_OPEN, &callbacks, NULL));
    g_assert_cmpint(errno, ==, EINVAL);
}

#define ADD(name, fn) g_test_add(name, Fixture, NULL, fixture_setup, fn, fixture_teardown)

int main(int argc, char **argv) {
    g_test_init(&argc, &argv, NULL);
    signal(SIGPIPE, SIG_IGN);
    ADD("/l2cap-tunnel/connect-and-rx", test_connect_and_rx);
    ADD("/l2cap-tunnel/reject", test_reject);
    ADD("/l2cap-tunnel/sdus-fit-the-mtu", test_sdus_fit_the_mtu);
    ADD("/l2cap-tunnel/back-pressure", test_back_pressure);
    ADD("/l2cap-tunnel/close-sends-the-queue-first", test_close_sends_the_queue_first);
    ADD("/l2cap-tunnel/close-gives-up-on-a-stuck-queue", test_close_gives_up_on_a_stuck_queue);
    ADD("/l2cap-tunnel/central-closes", test_central_closes);
    ADD("/l2cap-tunnel/reply-and-close-from-rx", test_reply_and_close_from_rx);
    ADD("/l2cap-tunnel/free-with-open-channels", test_free_with_open_channels);
    g_test_add_func("/l2cap-tunnel/psm-range", test_psm_range);
    return g_test_run();
}
