// FORK PATCH: #29: Linux desktop portal org.freedesktop.portal.GlobalShortcuts over D-Bus.
#define _POSIX_C_SOURCE 200809L
#include "ui_linux.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if UI_LINUX_HAS_SHELL && UI_LINUX_HAS_ATSPI
#include <dbus/dbus.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>
UI_LINUX_DEP_LIB("dbus-1");

#define PORTAL_SC_EV_CAP 64u
#define PORTAL_SC_ID_CAP 128u
#define PORTAL_SC_WAIT_MS 5000

typedef struct {
    uint64_t        handle;
    DBusConnection *bus;
    char            session_path[256];
    char            sender_clean[128];
    uint32_t        req_seq;
    char            evs[PORTAL_SC_EV_CAP][PORTAL_SC_ID_CAP];
    uint32_t        ev_head;
    uint32_t        ev_tail;
    atomic_bool     stop;
    pthread_mutex_t bus_mu;
    pthread_mutex_t ev_mu;
    pthread_t       thread;
    bool            thread_started;
    bool            filter_added;
    bool            session_created;
} PortalShortcutsState;

static pthread_mutex_t       g_psc_mu = PTHREAD_MUTEX_INITIALIZER;
static PortalShortcutsState *g_psc = NULL;
static uint64_t              g_psc_seq = 0u;

static uint64_t psc_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000uLL + (uint64_t)ts.tv_nsec / 1000000uLL;
}

// Clamps UTF-8 input to cap-1 bytes on a valid RFC 3629 codepoint boundary so libdbus never aborts.
static void ui_utf8_clamp(char *dst, size_t cap, const uint8_t *src, uint64_t len) {
    if (cap == 0u) return;
    size_t out = 0u;
    size_t max_out = cap - 1u;
    if (src && len > 0u) {
        uint64_t i = 0u;
        while (i < len && out < max_out) {
            uint8_t b0 = src[i];
            if (b0 == 0u) break;
            size_t seq = 0u;
            if (b0 < 0x80u) {
                seq = 1u;
            } else if (b0 >= 0xC2u && b0 <= 0xDFu && i + 1u < len &&
                       (src[i + 1u] & 0xC0u) == 0x80u) {
                seq = 2u;
            } else if (b0 >= 0xE0u && b0 <= 0xEFu && i + 2u < len &&
                       (src[i + 1u] & 0xC0u) == 0x80u && (src[i + 2u] & 0xC0u) == 0x80u &&
                       !(b0 == 0xE0u && src[i + 1u] < 0xA0u) &&
                       !(b0 == 0xEDu && src[i + 1u] >= 0xA0u)) {
                seq = 3u;
            } else if (b0 >= 0xF0u && b0 <= 0xF4u && i + 3u < len &&
                       (src[i + 1u] & 0xC0u) == 0x80u && (src[i + 2u] & 0xC0u) == 0x80u &&
                       (src[i + 3u] & 0xC0u) == 0x80u &&
                       !(b0 == 0xF0u && src[i + 1u] < 0x90u) &&
                       !(b0 == 0xF4u && src[i + 1u] >= 0x90u)) {
                seq = 4u;
            } else {
                i++;
                continue;
            }
            if (out + seq > max_out) break;
            for (size_t k = 0u; k < seq; k++) dst[out++] = (char)src[i + k];
            i += seq;
        }
    }
    dst[out] = '\0';
}

static const char *psc_safe_str(const char *s) {
    return (s && dbus_validate_utf8(s, NULL)) ? s : "";
}

static void psc_dict_str(DBusMessageIter *dict, const char *key, const char *val) {
    const char *safe_k = psc_safe_str(key);
    const char *safe_v = psc_safe_str(val);
    DBusMessageIter e, v;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &e);
    dbus_message_iter_append_basic(&e, DBUS_TYPE_STRING, &safe_k);
    dbus_message_iter_open_container(&e, DBUS_TYPE_VARIANT, "s", &v);
    dbus_message_iter_append_basic(&v, DBUS_TYPE_STRING, &safe_v);
    dbus_message_iter_close_container(&e, &v);
    dbus_message_iter_close_container(dict, &e);
}

static void psc_push_ev_locked(PortalShortcutsState *p, const char *id) {
    if (!id || id[0] == '\0') return;
    uint32_t next = (p->ev_tail + 1u) % PORTAL_SC_EV_CAP;
    if (next == p->ev_head) p->ev_head = (p->ev_head + 1u) % PORTAL_SC_EV_CAP;
    snprintf(p->evs[p->ev_tail], PORTAL_SC_ID_CAP, "%s", id);
    p->ev_tail = next;
}

// Forward declaration so psc_wait_response preserves Activated signals arriving mid-call.
static DBusHandlerResult psc_filter(DBusConnection *bus, DBusMessage *msg, void *ud);

// Waits for org.freedesktop.portal.Request::Response on `req_path`. Returns 0 on success, non-zero otherwise.
static int psc_wait_response(PortalShortcutsState *p, const char *req_path, char *out_session, size_t out_cap) {
    DBusConnection *bus = p->bus;
    uint64_t deadline = psc_now_ms() + PORTAL_SC_WAIT_MS;
    while (psc_now_ms() < deadline) {
        DBusMessage *m = dbus_connection_pop_message(bus);
        if (m) {
            const char *path = dbus_message_get_path(m);
            if (dbus_message_is_signal(m, "org.freedesktop.portal.Request", "Response") &&
                path && strcmp(path, req_path) == 0) {
                DBusMessageIter it;
                uint32_t code = 2u;
                if (dbus_message_iter_init(m, &it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_UINT32) {
                    dbus_message_iter_get_basic(&it, &code);
                    if (code == 0u && out_session && out_cap > 0u &&
                        dbus_message_iter_next(&it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_ARRAY) {
                        DBusMessageIter dict;
                        dbus_message_iter_recurse(&it, &dict);
                        while (dbus_message_iter_get_arg_type(&dict) == DBUS_TYPE_DICT_ENTRY) {
                            DBusMessageIter entry, var;
                            const char *k = NULL;
                            dbus_message_iter_recurse(&dict, &entry);
                            if (dbus_message_iter_get_arg_type(&entry) == DBUS_TYPE_STRING) {
                                dbus_message_iter_get_basic(&entry, &k);
                                if (k && strcmp(k, "session_handle") == 0 &&
                                    dbus_message_iter_next(&entry) &&
                                    dbus_message_iter_get_arg_type(&entry) == DBUS_TYPE_VARIANT) {
                                    dbus_message_iter_recurse(&entry, &var);
                                    int t = dbus_message_iter_get_arg_type(&var);
                                    if (t == DBUS_TYPE_STRING || t == DBUS_TYPE_OBJECT_PATH) {
                                        const char *sh = NULL;
                                        dbus_message_iter_get_basic(&var, &sh);
                                        if (sh && sh[0] != '\0' && strlen(sh) < out_cap && dbus_validate_path(sh, NULL)) {
                                            snprintf(out_session, out_cap, "%s", sh);
                                        } else {
                                            out_session[0] = '\0';
                                            code = 2u;
                                        }
                                    }
                                }
                            }
                            dbus_message_iter_next(&dict);
                        }
                    }
                }
                dbus_message_unref(m);
                return code == 0u ? 0 : -1;
            }
            (void)psc_filter(bus, m, p);
            dbus_message_unref(m);
        } else if (!dbus_connection_read_write(bus, 50)) {
            return -1;
        }
    }
    return -1;
}

static DBusHandlerResult psc_filter(DBusConnection *bus, DBusMessage *msg, void *ud) {
    (void)bus;
    PortalShortcutsState *p = (PortalShortcutsState *)ud;
    if (dbus_message_is_signal(msg, "org.freedesktop.portal.GlobalShortcuts", "Activated")) {
        DBusMessageIter it;
        const char *sess = NULL, *sc_id = NULL;
        if (dbus_message_iter_init(msg, &it) &&
            (dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_OBJECT_PATH ||
             dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_STRING)) {
            dbus_message_iter_get_basic(&it, &sess);
            if (sess && strcmp(sess, p->session_path) == 0 &&
                dbus_message_iter_next(&it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_STRING) {
                dbus_message_iter_get_basic(&it, &sc_id);
                if (sc_id) {
                    pthread_mutex_lock(&p->ev_mu);
                    psc_push_ev_locked(p, sc_id);
                    pthread_mutex_unlock(&p->ev_mu);
                }
            }
        }
    }
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

static void *psc_thread_main(void *arg) {
    PortalShortcutsState *p = (PortalShortcutsState *)arg;
    while (!atomic_load_explicit(&p->stop, memory_order_acquire)) {
        pthread_mutex_lock(&p->bus_mu);
        bool ok = dbus_connection_read_write_dispatch(p->bus, 25);
        pthread_mutex_unlock(&p->bus_mu);
        if (!ok) break;
        struct timespec ts = { 0, 10000000L };
        nanosleep(&ts, NULL);
    }
    return NULL;
}

static void psc_destroy(PortalShortcutsState *p) {
    if (!p) return;
    atomic_store_explicit(&p->stop, true, memory_order_release);
    if (p->thread_started) pthread_join(p->thread, NULL);
    if (p->bus) {
        if (p->session_created && p->session_path[0] != '\0' && dbus_validate_path(p->session_path, NULL)) {
            DBusMessage *m = dbus_message_new_method_call(
                "org.freedesktop.portal.Desktop", p->session_path,
                "org.freedesktop.portal.Session", "Close"
            );
            if (m) {
                dbus_connection_send(p->bus, m, NULL);
                dbus_connection_flush(p->bus);
                dbus_message_unref(m);
            }
        }
        if (p->filter_added) {
            dbus_connection_remove_filter(p->bus, psc_filter, p);
        }
        dbus_connection_close(p->bus);
        dbus_connection_unref(p->bus);
    }
    pthread_mutex_destroy(&p->bus_mu);
    pthread_mutex_destroy(&p->ev_mu);
    free(p);
}

uint64_t blood_ui_portal_shortcuts_open(void) {
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *bus = dbus_bus_get_private(DBUS_BUS_SESSION, &err);
    if (!bus) {
        dbus_error_free(&err);
        return 0uLL;
    }
    dbus_connection_set_exit_on_disconnect(bus, FALSE);

    PortalShortcutsState *p = (PortalShortcutsState *)calloc(1u, sizeof(PortalShortcutsState));
    if (!p) {
        dbus_connection_close(bus);
        dbus_connection_unref(bus);
        return 0uLL;
    }
    pthread_mutex_init(&p->bus_mu, NULL);
    pthread_mutex_init(&p->ev_mu, NULL);
    p->bus = bus;

    const char *unique = dbus_bus_get_unique_name(bus);
    snprintf(p->sender_clean, sizeof(p->sender_clean), "%s", unique && unique[0] == ':' ? unique + 1 : "");
    for (char *c = p->sender_clean; *c; c++) if (*c == '.') *c = '_';

    dbus_bus_add_match(bus, "type='signal',interface='org.freedesktop.portal.Request',member='Response'", &err);
    if (dbus_error_is_set(&err)) { dbus_error_free(&err); psc_destroy(p); return 0uLL; }
    dbus_bus_add_match(bus, "type='signal',interface='org.freedesktop.portal.GlobalShortcuts',member='Activated'", &err);
    if (dbus_error_is_set(&err)) { dbus_error_free(&err); psc_destroy(p); return 0uLL; }

    char req_tok[64], sess_tok[64], req_path[256];
    uint32_t seq = ++p->req_seq;
    snprintf(req_tok, sizeof(req_tok), "blood_gs_req_%ld_%u", (long)getpid(), seq);
    snprintf(sess_tok, sizeof(sess_tok), "blood_gs_sess_%ld_%u", (long)getpid(), seq);
    snprintf(req_path, sizeof(req_path), "/org/freedesktop/portal/desktop/request/%s/%s", p->sender_clean, req_tok);
    snprintf(p->session_path, sizeof(p->session_path), "/org/freedesktop/portal/desktop/session/%s/%s", p->sender_clean, sess_tok);

    DBusMessage *call = dbus_message_new_method_call(
        "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
        "org.freedesktop.portal.GlobalShortcuts", "CreateSession"
    );
    if (!call) { psc_destroy(p); return 0uLL; }
    DBusMessageIter it, dict;
    dbus_message_iter_init_append(call, &it);
    dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &dict);
    psc_dict_str(&dict, "handle_token", req_tok);
    psc_dict_str(&dict, "session_handle_token", sess_tok);
    dbus_message_iter_close_container(&it, &dict);

    DBusMessage *rep = dbus_connection_send_with_reply_and_block(bus, call, PORTAL_SC_WAIT_MS, &err);
    dbus_message_unref(call);
    if (!rep) {
        dbus_error_free(&err);
        psc_destroy(p);
        return 0uLL;
    }
    const char *got_path = NULL;
    if (dbus_message_get_args(rep, NULL, DBUS_TYPE_OBJECT_PATH, &got_path, DBUS_TYPE_INVALID) &&
        got_path && strlen(got_path) < sizeof(req_path) && dbus_validate_path(got_path, NULL)) {
        snprintf(req_path, sizeof(req_path), "%s", got_path);
    }
    dbus_message_unref(rep);

    if (psc_wait_response(p, req_path, p->session_path, sizeof(p->session_path)) != 0 ||
        p->session_path[0] == '\0' || !dbus_validate_path(p->session_path, NULL)) {
        psc_destroy(p);
        return 0uLL;
    }
    p->session_created = true;

    if (!dbus_connection_add_filter(bus, psc_filter, p, NULL)) {
        psc_destroy(p);
        return 0uLL;
    }
    p->filter_added = true;
    if (pthread_create(&p->thread, NULL, psc_thread_main, p) != 0) {
        psc_destroy(p);
        return 0uLL;
    }
    p->thread_started = true;

    pthread_mutex_lock(&g_psc_mu);
    p->handle = ++g_psc_seq;
    PortalShortcutsState *old = g_psc;
    g_psc = p;
    pthread_mutex_unlock(&g_psc_mu);
    if (old) psc_destroy(old);
    return p->handle;
}

uint64_t blood_ui_portal_shortcuts_bind(uint64_t handle, const uint8_t *encoded, uint64_t encoded_len) {
    if (handle == 0uLL) return 0uLL;
    pthread_mutex_lock(&g_psc_mu);
    PortalShortcutsState *p = (g_psc && g_psc->handle == handle) ? g_psc : NULL;
    if (!p) {
        pthread_mutex_unlock(&g_psc_mu);
        return 0uLL;
    }
    pthread_mutex_lock(&p->bus_mu);
    char req_tok[64], req_path[256];
    uint32_t seq = ++p->req_seq;
    snprintf(req_tok, sizeof(req_tok), "blood_gs_bind_%ld_%u", (long)getpid(), seq);
    snprintf(req_path, sizeof(req_path), "/org/freedesktop/portal/desktop/request/%s/%s", p->sender_clean, req_tok);

    if (!dbus_validate_path(p->session_path, NULL)) {
        pthread_mutex_unlock(&p->bus_mu);
        pthread_mutex_unlock(&g_psc_mu);
        return 0uLL;
    }
    DBusMessage *call = dbus_message_new_method_call(
        "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
        "org.freedesktop.portal.GlobalShortcuts", "BindShortcuts"
    );
    uint64_t ok = 0uLL;
    if (call) {
        DBusMessageIter it, arr, opts;
        const char *sess = p->session_path;
        const char *parent = "";
        dbus_message_iter_init_append(call, &it);
        dbus_message_iter_append_basic(&it, DBUS_TYPE_OBJECT_PATH, &sess);
        dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "(sa{sv})", &arr);
        uint64_t i = 0u;
        while (encoded && i < encoded_len) {
            uint64_t line_end = i;
            while (line_end < encoded_len && encoded[line_end] != '\n') line_end++;
            if (line_end > i) {
                uint64_t t1 = i;
                while (t1 < line_end && encoded[t1] != '\t') t1++;
                uint64_t t2 = t1 < line_end ? t1 + 1u : line_end;
                while (t2 < line_end && encoded[t2] != '\t') t2++;
                if (t1 > i && t1 < line_end && t2 < line_end) {
                    char id[128], trig[128], desc[256];
                    ui_utf8_clamp(id, sizeof(id), encoded + i, t1 - i);
                    ui_utf8_clamp(trig, sizeof(trig), encoded + t1 + 1u, t2 - (t1 + 1u));
                    ui_utf8_clamp(desc, sizeof(desc), encoded + t2 + 1u, line_end - (t2 + 1u));
                    if (id[0] != '\0' && dbus_validate_utf8(id, NULL)) {
                        DBusMessageIter st, sdict;
                        const char *idp = id;
                        dbus_message_iter_open_container(&arr, DBUS_TYPE_STRUCT, NULL, &st);
                        dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &idp);
                        dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "{sv}", &sdict);
                        psc_dict_str(&sdict, "description", desc[0] ? desc : id);
                        if (trig[0] != '\0') psc_dict_str(&sdict, "preferred_trigger", trig);
                        dbus_message_iter_close_container(&st, &sdict);
                        dbus_message_iter_close_container(&arr, &st);
                    }
                }
            }
            i = line_end < encoded_len ? line_end + 1u : encoded_len;
        }
        dbus_message_iter_close_container(&it, &arr);
        dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &parent);
        dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &opts);
        psc_dict_str(&opts, "handle_token", req_tok);
        dbus_message_iter_close_container(&it, &opts);

        DBusError err;
        dbus_error_init(&err);
        DBusMessage *rep = dbus_connection_send_with_reply_and_block(p->bus, call, PORTAL_SC_WAIT_MS, &err);
        dbus_message_unref(call);
        if (rep) {
            const char *got_path = NULL;
            if (dbus_message_get_args(rep, NULL, DBUS_TYPE_OBJECT_PATH, &got_path, DBUS_TYPE_INVALID) &&
                got_path && strlen(got_path) < sizeof(req_path) && dbus_validate_path(got_path, NULL)) {
                snprintf(req_path, sizeof(req_path), "%s", got_path);
            }
            dbus_message_unref(rep);
            if (psc_wait_response(p, req_path, NULL, 0u) == 0) ok = 1uLL;
        } else {
            dbus_error_free(&err);
        }
    }
    pthread_mutex_unlock(&p->bus_mu);
    pthread_mutex_unlock(&g_psc_mu);
    return ok;
}

uint64_t blood_ui_portal_shortcuts_poll(uint64_t handle, uint8_t *out_id, uint64_t out_cap) {
    if (handle == 0uLL || !out_id || out_cap == 0uLL) return 0uLL;
    uint64_t n = 0uLL;
    pthread_mutex_lock(&g_psc_mu);
    PortalShortcutsState *p = (g_psc && g_psc->handle == handle) ? g_psc : NULL;
    if (p) {
        pthread_mutex_lock(&p->ev_mu);
        if (p->ev_head != p->ev_tail) {
            size_t len = strlen(p->evs[p->ev_head]);
            if (len > (size_t)out_cap) len = (size_t)out_cap;
            memcpy(out_id, p->evs[p->ev_head], len);
            n = (uint64_t)len;
            p->ev_head = (p->ev_head + 1u) % PORTAL_SC_EV_CAP;
        }
        pthread_mutex_unlock(&p->ev_mu);
    }
    pthread_mutex_unlock(&g_psc_mu);
    return n;
}

void blood_ui_portal_shortcuts_close(uint64_t handle) {
    if (handle == 0uLL) return;
    pthread_mutex_lock(&g_psc_mu);
    PortalShortcutsState *p = (g_psc && g_psc->handle == handle) ? g_psc : NULL;
    if (p) g_psc = NULL;
    pthread_mutex_unlock(&g_psc_mu);
    if (p) psc_destroy(p);
}

#elif UI_LINUX_HAS_SHELL
uint64_t blood_ui_portal_shortcuts_open(void) { return 0uLL; }
uint64_t blood_ui_portal_shortcuts_bind(uint64_t handle, const uint8_t *encoded, uint64_t encoded_len) {
    (void)handle; (void)encoded; (void)encoded_len; return 0uLL;
}
uint64_t blood_ui_portal_shortcuts_poll(uint64_t handle, uint8_t *out_id, uint64_t out_cap) {
    (void)handle; (void)out_id; (void)out_cap; return 0uLL;
}
void blood_ui_portal_shortcuts_close(uint64_t handle) { (void)handle; }
#endif
