/*
 * Recognising a --pty server's end of session (BLE_SSH_PTY_END_MARKER) on the client side.
 *
 * Over GATT the server sends the marker and then drops the link; a link that drops without
 * it is a real drop. The client keeps the last bytes it received, whatever the sizes of the
 * notifications they came in, and checks them when the link drops. The marker itself is
 * passed on to the terminal like any other output.
 */

#ifndef BLE_SSH_END_MARKER_H
#define BLE_SSH_END_MARKER_H

#include <glib.h>
#include <string.h>

#include "ble_ssh.h"

#define BLE_SSH_END_MARKER_LEN (sizeof(BLE_SSH_PTY_END_MARKER) - 1)

typedef struct {
    guint8 bytes[BLE_SSH_END_MARKER_LEN]; // the last bytes received, oldest first
    gsize len;
} BleSshTail;

/* Add bytes received from the server. */
static inline void ble_ssh_tail_feed(BleSshTail *tail, const guint8 *data, gsize len) {
    if (len >= BLE_SSH_END_MARKER_LEN) {
        memcpy(tail->bytes, data + len - BLE_SSH_END_MARKER_LEN, BLE_SSH_END_MARKER_LEN);
        tail->len = BLE_SSH_END_MARKER_LEN;
        return;
    }
    const gsize keep = MIN(tail->len, BLE_SSH_END_MARKER_LEN - len);
    memmove(tail->bytes, tail->bytes + tail->len - keep, keep);
    if (len > 0) memcpy(tail->bytes + keep, data, len);
    tail->len = keep + len;
}

/* Whether the last bytes received are the end marker. */
static inline gboolean ble_ssh_tail_is_end_marker(const BleSshTail *tail) {
    return tail->len == BLE_SSH_END_MARKER_LEN &&
           memcmp(tail->bytes, BLE_SSH_PTY_END_MARKER, BLE_SSH_END_MARKER_LEN) == 0;
}

#endif
