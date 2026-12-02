/*
 * Tests for end_marker.h: the client recognises a --pty server's end marker however the
 * notifications split it, and only when it is the last thing received.
 */

#include <glib.h>
#include <string.h>

#include "end_marker.h"

#define MARKER ((const guint8 *) BLE_SSH_PTY_END_MARKER)
#define MLEN BLE_SSH_END_MARKER_LEN

static void feed_str(BleSshTail *tail, const char *text) {
    ble_ssh_tail_feed(tail, (const guint8 *) text, strlen(text));
}

static void test_whole(void) {
    BleSshTail tail = {0};
    g_assert_false(ble_ssh_tail_is_end_marker(&tail));
    ble_ssh_tail_feed(&tail, MARKER, MLEN);
    g_assert_true(ble_ssh_tail_is_end_marker(&tail));
}

// Output and marker in one notification, longer than the marker.
static void test_after_output_in_one_notification(void) {
    BleSshTail tail = {0};
    gchar *all = g_strconcat("$ exit\r\nlogout", BLE_SSH_PTY_END_MARKER, NULL);
    feed_str(&tail, all);
    g_assert_true(ble_ssh_tail_is_end_marker(&tail));
    g_free(all);
}

// Split in two at every point, after some output.
static void test_every_split(void) {
    for (gsize split = 0; split <= MLEN; split++) {
        BleSshTail tail = {0};
        feed_str(&tail, "some output before the end");
        ble_ssh_tail_feed(&tail, MARKER, split);
        ble_ssh_tail_feed(&tail, MARKER + split, MLEN - split);
        g_assert_true(ble_ssh_tail_is_end_marker(&tail));
    }
}

static void test_one_byte_at_a_time(void) {
    BleSshTail tail = {0};
    feed_str(&tail, "x");
    for (gsize i = 0; i < MLEN; i++) {
        g_assert_false(ble_ssh_tail_is_end_marker(&tail));
        ble_ssh_tail_feed(&tail, MARKER + i, 1);
    }
    g_assert_true(ble_ssh_tail_is_end_marker(&tail));
}

static void test_empty_notifications(void) {
    BleSshTail tail = {0};
    ble_ssh_tail_feed(&tail, MARKER, 5);
    ble_ssh_tail_feed(&tail, NULL, 0);
    ble_ssh_tail_feed(&tail, MARKER + 5, MLEN - 5);
    ble_ssh_tail_feed(&tail, (const guint8 *) "", 0);
    g_assert_true(ble_ssh_tail_is_end_marker(&tail));
}

// The marker only counts when nothing came after it.
static void test_followed_by_more(void) {
    BleSshTail tail = {0};
    ble_ssh_tail_feed(&tail, MARKER, MLEN);
    feed_str(&tail, "$ ");
    g_assert_false(ble_ssh_tail_is_end_marker(&tail));

    // The same text in the middle of a larger notification is output, not the end.
    BleSshTail tail2 = {0};
    gchar *all = g_strconcat("cat log\r\n", BLE_SSH_PTY_END_MARKER, "next line\r\n", NULL);
    feed_str(&tail2, all);
    g_assert_false(ble_ssh_tail_is_end_marker(&tail2));
    g_free(all);
}

static void test_partial_and_lookalikes(void) {
    BleSshTail tail = {0};
    ble_ssh_tail_feed(&tail, MARKER, MLEN - 1); // the last \n missing
    g_assert_false(ble_ssh_tail_is_end_marker(&tail));

    BleSshTail tail2 = {0};
    ble_ssh_tail_feed(&tail2, MARKER + 2, MLEN - 2); // without the leading \r\n, at the start
    g_assert_false(ble_ssh_tail_is_end_marker(&tail2));

    BleSshTail tail3 = {0};
    feed_str(&tail3, "\r\n[ble-ssh: session ended]\n"); // \n instead of \r\n
    g_assert_false(ble_ssh_tail_is_end_marker(&tail3));
}

// Output then marker, cut into random notification sizes (1 to 40 bytes): always recognised;
// the output alone: never.
static void test_random_splits(void) {
    GRand *rand = g_rand_new_with_seed(20261202);
    GString *output = g_string_new(NULL);
    for (int i = 0; i < 50; i++) g_string_append_printf(output, "line %d of the session\r\n", i);
    gchar *with_marker = g_strconcat(output->str, BLE_SSH_PTY_END_MARKER, NULL);

    for (int round = 0; round < 500; round++) {
        const gboolean marker = round % 2 == 0;
        const char *text = marker ? with_marker : output->str;
        const gsize len = strlen(text);
        BleSshTail tail = {0};
        for (gsize offset = 0; offset < len;) {
            const gsize size = (gsize) g_rand_int_range(rand, 1, 41); // MIN evaluates twice
            const gsize n = MIN(size, len - offset);
            ble_ssh_tail_feed(&tail, (const guint8 *) text + offset, n);
            offset += n;
        }
        g_assert_true(ble_ssh_tail_is_end_marker(&tail) == marker);
    }
    g_free(with_marker);
    g_string_free(output, TRUE);
    g_rand_free(rand);
}

int main(int argc, char **argv) {
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/end-marker/whole", test_whole);
    g_test_add_func("/end-marker/after-output", test_after_output_in_one_notification);
    g_test_add_func("/end-marker/every-split", test_every_split);
    g_test_add_func("/end-marker/one-byte-at-a-time", test_one_byte_at_a_time);
    g_test_add_func("/end-marker/empty-notifications", test_empty_notifications);
    g_test_add_func("/end-marker/followed-by-more", test_followed_by_more);
    g_test_add_func("/end-marker/partial-and-lookalikes", test_partial_and_lookalikes);
    g_test_add_func("/end-marker/random-splits", test_random_splits);
    return g_test_run();
}
