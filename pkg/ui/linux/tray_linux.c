// FORK PATCH: #26: Linux system tray icon over D-Bus (org.kde.StatusNotifierItem + com.canonical.dbusmenu).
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
#include <unistd.h>
UI_LINUX_DEP_LIB("dbus-1");

#define TRAY_MAX_ITEMS 64u
#define TRAY_EV_CAP    64u
#define TRAY_MAX_ICON  (256u * 256u * 4u)

typedef struct {
    uint32_t id;
    uint32_t flags; // bit 0: enabled, bit 1: checked, bit 2: separator
    char     label[160];
} TrayMenuItem;

typedef struct {
    uint32_t kind; // 1 = activate, 2 = menu
    uint32_t id;
} TrayEv;

typedef struct {
    uint64_t        handle;
    char            id[128];
    char            title[128];
    char            tooltip[256];
    uint8_t        *icon_argb; // network-byte-order ARGB32 (big-endian)
    int32_t         icon_w;
    int32_t         icon_h;
    TrayMenuItem    items[TRAY_MAX_ITEMS];
    uint32_t        item_n;
    uint32_t        menu_rev;
    TrayEv          evs[TRAY_EV_CAP];
    uint32_t        ev_head;
    uint32_t        ev_tail;
    bool            dirty_tooltip;
    bool            dirty_menu;
    bool            need_register;
    atomic_bool     stop;
    pthread_mutex_t mu;
    pthread_t       thread;
    bool            thread_started;
    DBusConnection *bus;
    char            bus_name[128];
} LinuxTray;

static pthread_mutex_t g_tray_mu = PTHREAD_MUTEX_INITIALIZER;
static LinuxTray      *g_tray = NULL;
static uint64_t        g_tray_seq = 0u;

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

static const char *safe_dbus_str(const char *s) {
    return (s && dbus_validate_utf8(s, NULL)) ? s : "";
}

// Converts RGBA8888 to network-byte-order (big-endian) ARGB32 required by StatusNotifierItem IconPixmap.
static uint8_t *rgba_to_argb_be(const uint8_t *rgba, uint32_t w, uint32_t h) {
    if (!rgba || w == 0u || h == 0u || w > 256u || h > 256u) return NULL;
    size_t npx = (size_t)w * (size_t)h;
    uint8_t *out = (uint8_t *)malloc(npx * 4u);
    if (!out) return NULL;
    for (size_t i = 0u; i < npx; i++) {
        out[i * 4u + 0u] = rgba[i * 4u + 3u]; // A
        out[i * 4u + 1u] = rgba[i * 4u + 0u]; // R
        out[i * 4u + 2u] = rgba[i * 4u + 1u]; // G
        out[i * 4u + 3u] = rgba[i * 4u + 2u]; // B
    }
    return out;
}

static uint32_t parse_menu_items(const uint8_t *buf, uint64_t len, TrayMenuItem *out, uint32_t cap) {
    uint32_t n = 0u;
    uint64_t i = 0u;
    while (i < len && n < cap) {
        uint64_t line_end = i;
        while (line_end < len && buf[line_end] != '\n') line_end++;
        if (line_end > i) {
            uint64_t t1 = i;
            while (t1 < line_end && buf[t1] != '\t') t1++;
            uint64_t t2 = t1 < line_end ? t1 + 1u : line_end;
            while (t2 < line_end && buf[t2] != '\t') t2++;
            if (t1 < line_end && t2 < line_end) {
                uint32_t id = 0u, flags = 0u;
                for (uint64_t k = i; k < t1; k++) {
                    if (buf[k] >= '0' && buf[k] <= '9') id = id * 10u + (uint32_t)(buf[k] - '0');
                }
                for (uint64_t k = t1 + 1u; k < t2; k++) {
                    if (buf[k] >= '0' && buf[k] <= '9') flags = flags * 10u + (uint32_t)(buf[k] - '0');
                }
                out[n].id = id;
                out[n].flags = flags;
                ui_utf8_clamp(out[n].label, sizeof(out[n].label), buf + t2 + 1u, line_end - (t2 + 1u));
                n++;
            }
        }
        i = line_end < len ? line_end + 1u : len;
    }
    return n;
}

static void tray_push_ev_locked(LinuxTray *t, uint32_t kind, uint32_t id) {
    uint32_t next = (t->ev_tail + 1u) % TRAY_EV_CAP;
    if (next == t->ev_head) t->ev_head = (t->ev_head + 1u) % TRAY_EV_CAP;
    t->evs[t->ev_tail].kind = kind;
    t->evs[t->ev_tail].id = id;
    t->ev_tail = next;
}

static bool tray_menu_item_clickable_locked(const LinuxTray *t, int32_t id) {
    if (id <= 0) return false;
    for (uint32_t i = 0u; i < t->item_n; i++) {
        if (t->items[i].id == (uint32_t)id) {
            return (t->items[i].flags & 1u) != 0u && (t->items[i].flags & 4u) == 0u;
        }
    }
    return false;
}

// ---- D-Bus helpers ----

static void append_variant_str(DBusMessageIter *parent, const char *s) {
    const char *safe = safe_dbus_str(s);
    DBusMessageIter v;
    dbus_message_iter_open_container(parent, DBUS_TYPE_VARIANT, "s", &v);
    dbus_message_iter_append_basic(&v, DBUS_TYPE_STRING, &safe);
    dbus_message_iter_close_container(parent, &v);
}

static void append_variant_bool(DBusMessageIter *parent, dbus_bool_t b) {
    DBusMessageIter v;
    dbus_message_iter_open_container(parent, DBUS_TYPE_VARIANT, "b", &v);
    dbus_message_iter_append_basic(&v, DBUS_TYPE_BOOLEAN, &b);
    dbus_message_iter_close_container(parent, &v);
}

static void append_variant_u32(DBusMessageIter *parent, uint32_t u) {
    DBusMessageIter v;
    dbus_message_iter_open_container(parent, DBUS_TYPE_VARIANT, "u", &v);
    dbus_message_iter_append_basic(&v, DBUS_TYPE_UINT32, &u);
    dbus_message_iter_close_container(parent, &v);
}

static void append_variant_i32(DBusMessageIter *parent, int32_t x) {
    DBusMessageIter v;
    dbus_message_iter_open_container(parent, DBUS_TYPE_VARIANT, "i", &v);
    dbus_message_iter_append_basic(&v, DBUS_TYPE_INT32, &x);
    dbus_message_iter_close_container(parent, &v);
}

static void append_variant_objpath(DBusMessageIter *parent, const char *p) {
    DBusMessageIter v;
    dbus_message_iter_open_container(parent, DBUS_TYPE_VARIANT, "o", &v);
    dbus_message_iter_append_basic(&v, DBUS_TYPE_OBJECT_PATH, &p);
    dbus_message_iter_close_container(parent, &v);
}

static void append_dict_str(DBusMessageIter *dict, const char *k, const char *s) {
    DBusMessageIter e;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &e);
    dbus_message_iter_append_basic(&e, DBUS_TYPE_STRING, &k);
    append_variant_str(&e, s);
    dbus_message_iter_close_container(dict, &e);
}

static void append_dict_bool(DBusMessageIter *dict, const char *k, dbus_bool_t b) {
    DBusMessageIter e;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &e);
    dbus_message_iter_append_basic(&e, DBUS_TYPE_STRING, &k);
    append_variant_bool(&e, b);
    dbus_message_iter_close_container(dict, &e);
}

static void append_dict_u32(DBusMessageIter *dict, const char *k, uint32_t u) {
    DBusMessageIter e;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &e);
    dbus_message_iter_append_basic(&e, DBUS_TYPE_STRING, &k);
    append_variant_u32(&e, u);
    dbus_message_iter_close_container(dict, &e);
}

static void append_dict_i32(DBusMessageIter *dict, const char *k, int32_t x) {
    DBusMessageIter e;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &e);
    dbus_message_iter_append_basic(&e, DBUS_TYPE_STRING, &k);
    append_variant_i32(&e, x);
    dbus_message_iter_close_container(dict, &e);
}

static void append_icon_pixmap_array(DBusMessageIter *parent, const LinuxTray *t) {
    DBusMessageIter arr;
    dbus_message_iter_open_container(parent, DBUS_TYPE_ARRAY, "(iiay)", &arr);
    if (t->icon_argb && t->icon_w > 0 && t->icon_h > 0) {
        DBusMessageIter st, bytes;
        dbus_message_iter_open_container(&arr, DBUS_TYPE_STRUCT, NULL, &st);
        dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &t->icon_w);
        dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &t->icon_h);
        dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "y", &bytes);
        int nbytes = t->icon_w * t->icon_h * 4;
        const uint8_t *p = t->icon_argb;
        dbus_message_iter_append_fixed_array(&bytes, DBUS_TYPE_BYTE, &p, nbytes);
        dbus_message_iter_close_container(&st, &bytes);
        dbus_message_iter_close_container(&arr, &st);
    }
    dbus_message_iter_close_container(parent, &arr);
}

static void append_tooltip_struct(DBusMessageIter *parent, const LinuxTray *t) {
    DBusMessageIter st, empty_arr;
    const char *empty = "";
    const char *title = safe_dbus_str(t->title);
    const char *tip = safe_dbus_str(t->tooltip);
    dbus_message_iter_open_container(parent, DBUS_TYPE_STRUCT, NULL, &st);
    dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &empty);
    dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "(iiay)", &empty_arr);
    dbus_message_iter_close_container(&st, &empty_arr);
    dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &title);
    dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &tip);
    dbus_message_iter_close_container(parent, &st);
}

static bool append_sni_prop(DBusMessageIter *parent, const LinuxTray *t, const char *prop) {
    if (strcmp(prop, "Category") == 0) { append_variant_str(parent, "ApplicationStatus"); return true; }
    if (strcmp(prop, "Id") == 0) { append_variant_str(parent, t->id); return true; }
    if (strcmp(prop, "Title") == 0) { append_variant_str(parent, t->title); return true; }
    if (strcmp(prop, "Status") == 0) { append_variant_str(parent, "Active"); return true; }
    if (strcmp(prop, "WindowId") == 0) { append_variant_u32(parent, 0u); return true; }
    if (strcmp(prop, "IconName") == 0) {
        append_variant_str(parent, t->icon_argb ? "" : t->id);
        return true;
    }
    if (strcmp(prop, "IconPixmap") == 0) {
        DBusMessageIter v;
        dbus_message_iter_open_container(parent, DBUS_TYPE_VARIANT, "a(iiay)", &v);
        append_icon_pixmap_array(&v, t);
        dbus_message_iter_close_container(parent, &v);
        return true;
    }
    if (strcmp(prop, "OverlayIconName") == 0 || strcmp(prop, "AttentionIconName") == 0 ||
        strcmp(prop, "AttentionMovieName") == 0 || strcmp(prop, "IconThemePath") == 0) {
        append_variant_str(parent, "");
        return true;
    }
    if (strcmp(prop, "OverlayIconPixmap") == 0 || strcmp(prop, "AttentionIconPixmap") == 0) {
        DBusMessageIter v, arr;
        dbus_message_iter_open_container(parent, DBUS_TYPE_VARIANT, "a(iiay)", &v);
        dbus_message_iter_open_container(&v, DBUS_TYPE_ARRAY, "(iiay)", &arr);
        dbus_message_iter_close_container(&v, &arr);
        dbus_message_iter_close_container(parent, &v);
        return true;
    }
    if (strcmp(prop, "ToolTip") == 0) {
        DBusMessageIter v;
        dbus_message_iter_open_container(parent, DBUS_TYPE_VARIANT, "(sa(iiay)ss)", &v);
        append_tooltip_struct(&v, t);
        dbus_message_iter_close_container(parent, &v);
        return true;
    }
    if (strcmp(prop, "ItemIsMenu") == 0) { append_variant_bool(parent, FALSE); return true; }
    if (strcmp(prop, "Menu") == 0) { append_variant_objpath(parent, "/MenuBar"); return true; }
    return false;
}

static void append_menu_item_props(DBusMessageIter *dict, const TrayMenuItem *it) {
    bool is_sep = (it->flags & 4u) != 0u;
    if (is_sep) {
        append_dict_str(dict, "type", "separator");
        append_dict_bool(dict, "visible", TRUE);
        return;
    }
    append_dict_str(dict, "label", it->label);
    append_dict_bool(dict, "enabled", (it->flags & 1u) != 0u ? TRUE : FALSE);
    append_dict_bool(dict, "visible", TRUE);
    if ((it->flags & 2u) != 0u) {
        append_dict_str(dict, "toggle-type", "checkmark");
        append_dict_i32(dict, "toggle-state", 1);
    }
}

static void append_menu_node(DBusMessageIter *parent, int32_t id, const LinuxTray *t, int32_t depth) {
    DBusMessageIter st, props, children;
    dbus_message_iter_open_container(parent, DBUS_TYPE_STRUCT, NULL, &st);
    dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &id);
    dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "{sv}", &props);
    if (id == 0) {
        append_dict_str(&props, "children-display", "submenu");
    } else {
        for (uint32_t i = 0u; i < t->item_n; i++) {
            int32_t iid = t->items[i].id > 0u ? (int32_t)t->items[i].id : (int32_t)(10000u + i);
            if (iid == id) {
                append_menu_item_props(&props, &t->items[i]);
                break;
            }
        }
    }
    dbus_message_iter_close_container(&st, &props);
    dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "v", &children);
    if (id == 0 && depth != 0) {
        for (uint32_t i = 0u; i < t->item_n; i++) {
            DBusMessageIter v;
            int32_t cid = t->items[i].id > 0u ? (int32_t)t->items[i].id : (int32_t)(10000u + i);
            dbus_message_iter_open_container(&children, DBUS_TYPE_VARIANT, "(ia{sv}av)", &v);
            append_menu_node(&v, cid, t, depth > 0 ? depth - 1 : -1);
            dbus_message_iter_close_container(&children, &v);
        }
    }
    dbus_message_iter_close_container(&st, &children);
    dbus_message_iter_close_container(parent, &st);
}

static const char *const SNI_INTROSPECT =
    "<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\"\n"
    "\"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">\n"
    "<node>\n"
    "  <interface name=\"org.kde.StatusNotifierItem\">\n"
    "    <property name=\"Category\" type=\"s\" access=\"read\"/>\n"
    "    <property name=\"Id\" type=\"s\" access=\"read\"/>\n"
    "    <property name=\"Title\" type=\"s\" access=\"read\"/>\n"
    "    <property name=\"Status\" type=\"s\" access=\"read\"/>\n"
    "    <property name=\"WindowId\" type=\"u\" access=\"read\"/>\n"
    "    <property name=\"IconName\" type=\"s\" access=\"read\"/>\n"
    "    <property name=\"IconPixmap\" type=\"a(iiay)\" access=\"read\"/>\n"
    "    <property name=\"ToolTip\" type=\"(sa(iiay)ss)\" access=\"read\"/>\n"
    "    <property name=\"ItemIsMenu\" type=\"b\" access=\"read\"/>\n"
    "    <property name=\"Menu\" type=\"o\" access=\"read\"/>\n"
    "    <method name=\"Activate\"><arg name=\"x\" type=\"i\" direction=\"in\"/><arg name=\"y\" type=\"i\" direction=\"in\"/></method>\n"
    "    <method name=\"SecondaryActivate\"><arg name=\"x\" type=\"i\" direction=\"in\"/><arg name=\"y\" type=\"i\" direction=\"in\"/></method>\n"
    "    <method name=\"ContextMenu\"><arg name=\"x\" type=\"i\" direction=\"in\"/><arg name=\"y\" type=\"i\" direction=\"in\"/></method>\n"
    "    <method name=\"Scroll\"><arg name=\"delta\" type=\"i\" direction=\"in\"/><arg name=\"orientation\" type=\"s\" direction=\"in\"/></method>\n"
    "    <signal name=\"NewTitle\"/>\n"
    "    <signal name=\"NewIcon\"/>\n"
    "    <signal name=\"NewToolTip\"/>\n"
    "  </interface>\n"
    "  <interface name=\"org.freedesktop.DBus.Properties\">\n"
    "    <method name=\"Get\"><arg name=\"iface\" type=\"s\" direction=\"in\"/><arg name=\"prop\" type=\"s\" direction=\"in\"/><arg name=\"val\" type=\"v\" direction=\"out\"/></method>\n"
    "    <method name=\"GetAll\"><arg name=\"iface\" type=\"s\" direction=\"in\"/><arg name=\"props\" type=\"a{sv}\" direction=\"out\"/></method>\n"
    "  </interface>\n"
    "  <interface name=\"org.freedesktop.DBus.Introspectable\">\n"
    "    <method name=\"Introspect\"><arg name=\"xml\" type=\"s\" direction=\"out\"/></method>\n"
    "  </interface>\n"
    "</node>\n";

static const char *const MENU_INTROSPECT =
    "<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\"\n"
    "\"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">\n"
    "<node>\n"
    "  <interface name=\"com.canonical.dbusmenu\">\n"
    "    <property name=\"Version\" type=\"u\" access=\"read\"/>\n"
    "    <property name=\"TextDirection\" type=\"s\" access=\"read\"/>\n"
    "    <property name=\"Status\" type=\"s\" access=\"read\"/>\n"
    "    <property name=\"IconThemePath\" type=\"as\" access=\"read\"/>\n"
    "    <method name=\"GetLayout\">\n"
    "      <arg name=\"parentId\" type=\"i\" direction=\"in\"/>\n"
    "      <arg name=\"recursionDepth\" type=\"i\" direction=\"in\"/>\n"
    "      <arg name=\"propertyNames\" type=\"as\" direction=\"in\"/>\n"
    "      <arg name=\"revision\" type=\"u\" direction=\"out\"/>\n"
    "      <arg name=\"layout\" type=\"(ia{sv}av)\" direction=\"out\"/>\n"
    "    </method>\n"
    "    <method name=\"GetGroupProperties\">\n"
    "      <arg name=\"ids\" type=\"ai\" direction=\"in\"/>\n"
    "      <arg name=\"propertyNames\" type=\"as\" direction=\"in\"/>\n"
    "      <arg name=\"properties\" type=\"a(ia{sv})\" direction=\"out\"/>\n"
    "    </method>\n"
    "    <method name=\"GetProperty\">\n"
    "      <arg name=\"id\" type=\"i\" direction=\"in\"/>\n"
    "      <arg name=\"name\" type=\"s\" direction=\"in\"/>\n"
    "      <arg name=\"value\" type=\"v\" direction=\"out\"/>\n"
    "    </method>\n"
    "    <method name=\"Event\">\n"
    "      <arg name=\"id\" type=\"i\" direction=\"in\"/>\n"
    "      <arg name=\"eventId\" type=\"s\" direction=\"in\"/>\n"
    "      <arg name=\"data\" type=\"v\" direction=\"in\"/>\n"
    "      <arg name=\"timestamp\" type=\"u\" direction=\"in\"/>\n"
    "    </method>\n"
    "    <method name=\"EventGroup\">\n"
    "      <arg name=\"events\" type=\"a(isvu)\" direction=\"in\"/>\n"
    "      <arg name=\"idErrors\" type=\"ai\" direction=\"out\"/>\n"
    "    </method>\n"
    "    <method name=\"AboutToShow\">\n"
    "      <arg name=\"id\" type=\"i\" direction=\"in\"/>\n"
    "      <arg name=\"needUpdate\" type=\"b\" direction=\"out\"/>\n"
    "    </method>\n"
    "    <method name=\"AboutToShowGroup\">\n"
    "      <arg name=\"ids\" type=\"ai\" direction=\"in\"/>\n"
    "      <arg name=\"updatesNeeded\" type=\"ai\" direction=\"out\"/>\n"
    "      <arg name=\"idErrors\" type=\"ai\" direction=\"out\"/>\n"
    "    </method>\n"
    "    <signal name=\"LayoutUpdated\">\n"
    "      <arg name=\"revision\" type=\"u\"/>\n"
    "      <arg name=\"parent\" type=\"i\"/>\n"
    "    </signal>\n"
    "  </interface>\n"
    "  <interface name=\"org.freedesktop.DBus.Properties\">\n"
    "    <method name=\"Get\"><arg name=\"iface\" type=\"s\" direction=\"in\"/><arg name=\"prop\" type=\"s\" direction=\"in\"/><arg name=\"val\" type=\"v\" direction=\"out\"/></method>\n"
    "    <method name=\"GetAll\"><arg name=\"iface\" type=\"s\" direction=\"in\"/><arg name=\"props\" type=\"a{sv}\" direction=\"out\"/></method>\n"
    "  </interface>\n"
    "  <interface name=\"org.freedesktop.DBus.Introspectable\">\n"
    "    <method name=\"Introspect\"><arg name=\"xml\" type=\"s\" direction=\"out\"/></method>\n"
    "  </interface>\n"
    "</node>\n";

static void register_with_watcher(DBusConnection *bus, const char *service) {
    DBusMessage *m = dbus_message_new_method_call(
        "org.kde.StatusNotifierWatcher",
        "/StatusNotifierWatcher",
        "org.kde.StatusNotifierWatcher",
        "RegisterStatusNotifierItem"
    );
    if (!m) return;
    dbus_message_append_args(m, DBUS_TYPE_STRING, &service, DBUS_TYPE_INVALID);
    dbus_connection_send(bus, m, NULL);
    dbus_connection_flush(bus);
    dbus_message_unref(m);
}

static DBusHandlerResult handle_sni(DBusConnection *bus, DBusMessage *msg, void *ud) {
    LinuxTray *t = (LinuxTray *)ud;
    if (dbus_message_is_method_call(msg, "org.freedesktop.DBus.Introspectable", "Introspect")) {
        DBusMessage *rep = dbus_message_new_method_return(msg);
        if (rep) {
            const char *xml = SNI_INTROSPECT;
            dbus_message_append_args(rep, DBUS_TYPE_STRING, &xml, DBUS_TYPE_INVALID);
            dbus_connection_send(bus, rep, NULL);
            dbus_message_unref(rep);
        }
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (dbus_message_is_method_call(msg, "org.freedesktop.DBus.Properties", "Get")) {
        const char *iface = NULL, *prop = NULL;
        if (!dbus_message_get_args(msg, NULL, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &prop, DBUS_TYPE_INVALID) || !prop)
            return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        DBusMessage *rep = dbus_message_new_method_return(msg);
        if (!rep) return DBUS_HANDLER_RESULT_HANDLED;
        DBusMessageIter it;
        dbus_message_iter_init_append(rep, &it);
        pthread_mutex_lock(&t->mu);
        bool ok = append_sni_prop(&it, t, prop);
        pthread_mutex_unlock(&t->mu);
        if (!ok) {
            dbus_message_unref(rep);
            rep = dbus_message_new_error(msg, DBUS_ERROR_UNKNOWN_PROPERTY, "unknown property");
        }
        if (rep) {
            dbus_connection_send(bus, rep, NULL);
            dbus_message_unref(rep);
        }
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (dbus_message_is_method_call(msg, "org.freedesktop.DBus.Properties", "GetAll")) {
        DBusMessage *rep = dbus_message_new_method_return(msg);
        if (!rep) return DBUS_HANDLER_RESULT_HANDLED;
        DBusMessageIter it, dict;
        dbus_message_iter_init_append(rep, &it);
        dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &dict);
        static const char *const props[] = {
            "Category", "Id", "Title", "Status", "WindowId",
            "IconName", "IconPixmap", "ToolTip", "ItemIsMenu", "Menu"
        };
        pthread_mutex_lock(&t->mu);
        for (size_t i = 0u; i < sizeof(props) / sizeof(props[0]); i++) {
            DBusMessageIter e;
            const char *k = props[i];
            dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &e);
            dbus_message_iter_append_basic(&e, DBUS_TYPE_STRING, &k);
            (void)append_sni_prop(&e, t, k);
            dbus_message_iter_close_container(&dict, &e);
        }
        pthread_mutex_unlock(&t->mu);
        dbus_message_iter_close_container(&it, &dict);
        dbus_connection_send(bus, rep, NULL);
        dbus_message_unref(rep);
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (dbus_message_is_method_call(msg, "org.kde.StatusNotifierItem", "Activate") ||
        dbus_message_is_method_call(msg, "org.kde.StatusNotifierItem", "SecondaryActivate")) {
        pthread_mutex_lock(&t->mu);
        tray_push_ev_locked(t, 1u, 0u);
        pthread_mutex_unlock(&t->mu);
        DBusMessage *rep = dbus_message_new_method_return(msg);
        if (rep) { dbus_connection_send(bus, rep, NULL); dbus_message_unref(rep); }
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (dbus_message_is_method_call(msg, "org.kde.StatusNotifierItem", "ContextMenu") ||
        dbus_message_is_method_call(msg, "org.kde.StatusNotifierItem", "Scroll")) {
        DBusMessage *rep = dbus_message_new_method_return(msg);
        if (rep) { dbus_connection_send(bus, rep, NULL); dbus_message_unref(rep); }
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

static DBusHandlerResult handle_menu(DBusConnection *bus, DBusMessage *msg, void *ud) {
    LinuxTray *t = (LinuxTray *)ud;
    if (dbus_message_is_method_call(msg, "org.freedesktop.DBus.Introspectable", "Introspect")) {
        DBusMessage *rep = dbus_message_new_method_return(msg);
        if (rep) {
            const char *xml = MENU_INTROSPECT;
            dbus_message_append_args(rep, DBUS_TYPE_STRING, &xml, DBUS_TYPE_INVALID);
            dbus_connection_send(bus, rep, NULL);
            dbus_message_unref(rep);
        }
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (dbus_message_is_method_call(msg, "org.freedesktop.DBus.Properties", "Get")) {
        const char *iface = NULL, *prop = NULL;
        if (!dbus_message_get_args(msg, NULL, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &prop, DBUS_TYPE_INVALID) || !prop)
            return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        DBusMessage *rep = dbus_message_new_method_return(msg);
        if (!rep) return DBUS_HANDLER_RESULT_HANDLED;
        DBusMessageIter it;
        dbus_message_iter_init_append(rep, &it);
        bool ok = true;
        if (strcmp(prop, "Version") == 0) append_variant_u32(&it, 3u);
        else if (strcmp(prop, "TextDirection") == 0) append_variant_str(&it, "ltr");
        else if (strcmp(prop, "Status") == 0) append_variant_str(&it, "normal");
        else if (strcmp(prop, "IconThemePath") == 0) {
            DBusMessageIter v, arr;
            dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "as", &v);
            dbus_message_iter_open_container(&v, DBUS_TYPE_ARRAY, "s", &arr);
            dbus_message_iter_close_container(&v, &arr);
            dbus_message_iter_close_container(&it, &v);
        } else ok = false;
        if (!ok) {
            dbus_message_unref(rep);
            rep = dbus_message_new_error(msg, DBUS_ERROR_UNKNOWN_PROPERTY, "unknown property");
        }
        if (rep) { dbus_connection_send(bus, rep, NULL); dbus_message_unref(rep); }
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (dbus_message_is_method_call(msg, "org.freedesktop.DBus.Properties", "GetAll")) {
        DBusMessage *rep = dbus_message_new_method_return(msg);
        if (!rep) return DBUS_HANDLER_RESULT_HANDLED;
        DBusMessageIter it, dict;
        dbus_message_iter_init_append(rep, &it);
        dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &dict);
        append_dict_u32(&dict, "Version", 3u);
        append_dict_str(&dict, "TextDirection", "ltr");
        append_dict_str(&dict, "Status", "normal");
        dbus_message_iter_close_container(&it, &dict);
        dbus_connection_send(bus, rep, NULL);
        dbus_message_unref(rep);
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (dbus_message_is_method_call(msg, "com.canonical.dbusmenu", "GetLayout")) {
        int32_t parent_id = 0, depth = -1;
        DBusMessageIter in;
        if (dbus_message_iter_init(msg, &in) && dbus_message_iter_get_arg_type(&in) == DBUS_TYPE_INT32) {
            dbus_message_iter_get_basic(&in, &parent_id);
            if (dbus_message_iter_next(&in) && dbus_message_iter_get_arg_type(&in) == DBUS_TYPE_INT32) {
                dbus_message_iter_get_basic(&in, &depth);
            }
        }
        DBusMessage *rep = dbus_message_new_method_return(msg);
        if (rep) {
            DBusMessageIter it;
            dbus_message_iter_init_append(rep, &it);
            pthread_mutex_lock(&t->mu);
            uint32_t rev = t->menu_rev;
            dbus_message_iter_append_basic(&it, DBUS_TYPE_UINT32, &rev);
            append_menu_node(&it, parent_id, t, depth);
            pthread_mutex_unlock(&t->mu);
            dbus_connection_send(bus, rep, NULL);
            dbus_message_unref(rep);
        }
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (dbus_message_is_method_call(msg, "com.canonical.dbusmenu", "GetGroupProperties")) {
        DBusMessage *rep = dbus_message_new_method_return(msg);
        if (rep) {
            DBusMessageIter out, arr, in, ids;
            dbus_message_iter_init_append(rep, &out);
            dbus_message_iter_open_container(&out, DBUS_TYPE_ARRAY, "(ia{sv})", &arr);
            if (dbus_message_iter_init(msg, &in) && dbus_message_iter_get_arg_type(&in) == DBUS_TYPE_ARRAY) {
                dbus_message_iter_recurse(&in, &ids);
                pthread_mutex_lock(&t->mu);
                while (dbus_message_iter_get_arg_type(&ids) == DBUS_TYPE_INT32) {
                    int32_t want = 0;
                    dbus_message_iter_get_basic(&ids, &want);
                    for (uint32_t i = 0u; i < t->item_n; i++) {
                        int32_t iid = t->items[i].id > 0u ? (int32_t)t->items[i].id : (int32_t)(10000u + i);
                        if (iid == want) {
                            DBusMessageIter st, dict;
                            dbus_message_iter_open_container(&arr, DBUS_TYPE_STRUCT, NULL, &st);
                            dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &iid);
                            dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "{sv}", &dict);
                            append_menu_item_props(&dict, &t->items[i]);
                            dbus_message_iter_close_container(&st, &dict);
                            dbus_message_iter_close_container(&arr, &st);
                            break;
                        }
                    }
                    dbus_message_iter_next(&ids);
                }
                pthread_mutex_unlock(&t->mu);
            }
            dbus_message_iter_close_container(&out, &arr);
            dbus_connection_send(bus, rep, NULL);
            dbus_message_unref(rep);
        }
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (dbus_message_is_method_call(msg, "com.canonical.dbusmenu", "GetProperty")) {
        int32_t want = 0;
        const char *name = NULL;
        DBusMessage *rep = NULL;
        if (dbus_message_get_args(msg, NULL, DBUS_TYPE_INT32, &want, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID) && name) {
            rep = dbus_message_new_method_return(msg);
            if (rep) {
                DBusMessageIter it;
                dbus_message_iter_init_append(rep, &it);
                pthread_mutex_lock(&t->mu);
                const char *found_label = "";
                bool found_enabled = true;
                for (uint32_t i = 0u; i < t->item_n; i++) {
                    if ((int32_t)t->items[i].id == want) {
                        found_label = t->items[i].label;
                        found_enabled = (t->items[i].flags & 1u) != 0u;
                        break;
                    }
                }
                if (strcmp(name, "label") == 0) append_variant_str(&it, found_label);
                else if (strcmp(name, "enabled") == 0) append_variant_bool(&it, found_enabled ? TRUE : FALSE);
                else append_variant_str(&it, "");
                pthread_mutex_unlock(&t->mu);
            }
        }
        if (!rep) rep = dbus_message_new_error(msg, DBUS_ERROR_INVALID_ARGS, "bad args");
        if (rep) { dbus_connection_send(bus, rep, NULL); dbus_message_unref(rep); }
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (dbus_message_is_method_call(msg, "com.canonical.dbusmenu", "Event")) {
        DBusMessageIter in;
        int32_t id = 0;
        const char *ev = NULL;
        if (dbus_message_iter_init(msg, &in) && dbus_message_iter_get_arg_type(&in) == DBUS_TYPE_INT32) {
            dbus_message_iter_get_basic(&in, &id);
            if (dbus_message_iter_next(&in) && dbus_message_iter_get_arg_type(&in) == DBUS_TYPE_STRING) {
                dbus_message_iter_get_basic(&in, &ev);
                if (ev && strcmp(ev, "clicked") == 0 && id > 0) {
                    pthread_mutex_lock(&t->mu);
                    if (tray_menu_item_clickable_locked(t, id)) {
                        tray_push_ev_locked(t, 2u, (uint32_t)id);
                    }
                    pthread_mutex_unlock(&t->mu);
                }
            }
        }
        DBusMessage *rep = dbus_message_new_method_return(msg);
        if (rep) { dbus_connection_send(bus, rep, NULL); dbus_message_unref(rep); }
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (dbus_message_is_method_call(msg, "com.canonical.dbusmenu", "EventGroup")) {
        DBusMessageIter in, arr;
        if (dbus_message_iter_init(msg, &in) && dbus_message_iter_get_arg_type(&in) == DBUS_TYPE_ARRAY) {
            dbus_message_iter_recurse(&in, &arr);
            while (dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_STRUCT) {
                DBusMessageIter st;
                dbus_message_iter_recurse(&arr, &st);
                int32_t id = 0;
                const char *ev = NULL;
                if (dbus_message_iter_get_arg_type(&st) == DBUS_TYPE_INT32) {
                    dbus_message_iter_get_basic(&st, &id);
                    if (dbus_message_iter_next(&st) && dbus_message_iter_get_arg_type(&st) == DBUS_TYPE_STRING) {
                        dbus_message_iter_get_basic(&st, &ev);
                        if (ev && strcmp(ev, "clicked") == 0 && id > 0) {
                            pthread_mutex_lock(&t->mu);
                            if (tray_menu_item_clickable_locked(t, id)) {
                                tray_push_ev_locked(t, 2u, (uint32_t)id);
                            }
                            pthread_mutex_unlock(&t->mu);
                        }
                    }
                }
                dbus_message_iter_next(&arr);
            }
        }
        DBusMessage *rep = dbus_message_new_method_return(msg);
        if (rep) {
            DBusMessageIter out, errs;
            dbus_message_iter_init_append(rep, &out);
            dbus_message_iter_open_container(&out, DBUS_TYPE_ARRAY, "i", &errs);
            dbus_message_iter_close_container(&out, &errs);
            dbus_connection_send(bus, rep, NULL);
            dbus_message_unref(rep);
        }
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (dbus_message_is_method_call(msg, "com.canonical.dbusmenu", "AboutToShow")) {
        DBusMessage *rep = dbus_message_new_method_return(msg);
        if (rep) {
            dbus_bool_t need = FALSE;
            dbus_message_append_args(rep, DBUS_TYPE_BOOLEAN, &need, DBUS_TYPE_INVALID);
            dbus_connection_send(bus, rep, NULL);
            dbus_message_unref(rep);
        }
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (dbus_message_is_method_call(msg, "com.canonical.dbusmenu", "AboutToShowGroup")) {
        DBusMessage *rep = dbus_message_new_method_return(msg);
        if (rep) {
            DBusMessageIter out, a1, a2;
            dbus_message_iter_init_append(rep, &out);
            dbus_message_iter_open_container(&out, DBUS_TYPE_ARRAY, "i", &a1);
            dbus_message_iter_close_container(&out, &a1);
            dbus_message_iter_open_container(&out, DBUS_TYPE_ARRAY, "i", &a2);
            dbus_message_iter_close_container(&out, &a2);
            dbus_connection_send(bus, rep, NULL);
            dbus_message_unref(rep);
        }
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

static DBusHandlerResult handle_watcher_owner(DBusConnection *bus, DBusMessage *msg, void *ud) {
    (void)bus;
    LinuxTray *t = (LinuxTray *)ud;
    if (dbus_message_is_signal(msg, "org.freedesktop.DBus", "NameOwnerChanged")) {
        const char *name = NULL, *old_owner = NULL, *new_owner = NULL;
        if (dbus_message_get_args(msg, NULL,
                                  DBUS_TYPE_STRING, &name,
                                  DBUS_TYPE_STRING, &old_owner,
                                  DBUS_TYPE_STRING, &new_owner,
                                  DBUS_TYPE_INVALID) &&
            name && strcmp(name, "org.kde.StatusNotifierWatcher") == 0 &&
            new_owner && new_owner[0] != '\0') {
            pthread_mutex_lock(&t->mu);
            t->need_register = true;
            pthread_mutex_unlock(&t->mu);
        }
    }
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

static const DBusObjectPathVTable g_sni_vt = { .unregister_function = NULL, .message_function = handle_sni };
static const DBusObjectPathVTable g_menu_vt = { .unregister_function = NULL, .message_function = handle_menu };

static void *tray_thread_main(void *arg) {
    LinuxTray *t = (LinuxTray *)arg;
    register_with_watcher(t->bus, t->bus_name);
    while (!atomic_load_explicit(&t->stop, memory_order_acquire)) {
        bool tip = false, menu = false, rereg = false;
        uint32_t rev = 0u;
        pthread_mutex_lock(&t->mu);
        tip = t->dirty_tooltip;
        t->dirty_tooltip = false;
        menu = t->dirty_menu;
        t->dirty_menu = false;
        rev = t->menu_rev;
        rereg = t->need_register;
        t->need_register = false;
        pthread_mutex_unlock(&t->mu);

        if (rereg) register_with_watcher(t->bus, t->bus_name);
        if (tip) {
            DBusMessage *sig = dbus_message_new_signal("/StatusNotifierItem", "org.kde.StatusNotifierItem", "NewToolTip");
            if (sig) { dbus_connection_send(t->bus, sig, NULL); dbus_message_unref(sig); }
        }
        if (menu) {
            DBusMessage *sig = dbus_message_new_signal("/MenuBar", "com.canonical.dbusmenu", "LayoutUpdated");
            if (sig) {
                int32_t parent = 0;
                dbus_message_append_args(sig, DBUS_TYPE_UINT32, &rev, DBUS_TYPE_INT32, &parent, DBUS_TYPE_INVALID);
                dbus_connection_send(t->bus, sig, NULL);
                dbus_message_unref(sig);
            }
        }
        if (tip || menu) dbus_connection_flush(t->bus);
        if (!dbus_connection_read_write_dispatch(t->bus, 50)) break;
    }
    dbus_connection_remove_filter(t->bus, handle_watcher_owner, t);
    dbus_connection_unregister_object_path(t->bus, "/StatusNotifierItem");
    dbus_connection_unregister_object_path(t->bus, "/MenuBar");
    dbus_connection_close(t->bus);
    dbus_connection_unref(t->bus);
    t->bus = NULL;
    return NULL;
}

uint64_t blood_ui_tray_open(
    const uint8_t *id, uint64_t id_len,
    const uint8_t *title, uint64_t title_len,
    const uint8_t *tooltip, uint64_t tooltip_len,
    const uint8_t *icon_rgba, uint64_t icon_rgba_len,
    uint32_t icon_w, uint32_t icon_h
) {
    if (!id || id_len == 0u) return 0uLL;
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *bus = dbus_bus_get_private(DBUS_BUS_SESSION, &err);
    if (!bus) {
        dbus_error_free(&err);
        return 0uLL;
    }
    dbus_connection_set_exit_on_disconnect(bus, FALSE);

    LinuxTray *t = (LinuxTray *)calloc(1u, sizeof(LinuxTray));
    if (!t) {
        dbus_connection_close(bus);
        dbus_connection_unref(bus);
        return 0uLL;
    }
    pthread_mutex_init(&t->mu, NULL);
    ui_utf8_clamp(t->id, sizeof(t->id), id, id_len);
    ui_utf8_clamp(t->title, sizeof(t->title), title, title_len);
    ui_utf8_clamp(t->tooltip, sizeof(t->tooltip), tooltip, tooltip_len);
    if (icon_rgba && icon_w > 0u && icon_h > 0u &&
        (uint64_t)icon_w * (uint64_t)icon_h * 4uLL == icon_rgba_len &&
        icon_rgba_len <= TRAY_MAX_ICON) {
        t->icon_argb = rgba_to_argb_be(icon_rgba, icon_w, icon_h);
        if (t->icon_argb) {
            t->icon_w = (int32_t)icon_w;
            t->icon_h = (int32_t)icon_h;
        }
    }
    t->menu_rev = 1u;
    t->bus = bus;

    pthread_mutex_lock(&g_tray_mu);
    uint64_t seq = ++g_tray_seq;
    pthread_mutex_unlock(&g_tray_mu);

    snprintf(t->bus_name, sizeof(t->bus_name), "org.kde.StatusNotifierItem-%ld-%llu",
             (long)getpid(), (unsigned long long)seq);
    dbus_bus_request_name(bus, t->bus_name, DBUS_NAME_FLAG_DO_NOT_QUEUE, &err);
    if (dbus_error_is_set(&err)) dbus_error_free(&err);

    dbus_bus_add_match(bus,
        "type='signal',interface='org.freedesktop.DBus',member='NameOwnerChanged',arg0='org.kde.StatusNotifierWatcher'",
        &err);
    if (dbus_error_is_set(&err)) dbus_error_free(&err);

    bool ok = dbus_connection_register_object_path(bus, "/StatusNotifierItem", &g_sni_vt, t)
           && dbus_connection_register_object_path(bus, "/MenuBar", &g_menu_vt, t)
           && dbus_connection_add_filter(bus, handle_watcher_owner, t, NULL);
    if (!ok) {
        dbus_connection_close(bus);
        dbus_connection_unref(bus);
        free(t->icon_argb);
        pthread_mutex_destroy(&t->mu);
        free(t);
        return 0uLL;
    }

    t->handle = seq;
    if (pthread_create(&t->thread, NULL, tray_thread_main, t) != 0) {
        dbus_connection_remove_filter(bus, handle_watcher_owner, t);
        dbus_connection_unregister_object_path(bus, "/StatusNotifierItem");
        dbus_connection_unregister_object_path(bus, "/MenuBar");
        dbus_connection_close(bus);
        dbus_connection_unref(bus);
        free(t->icon_argb);
        pthread_mutex_destroy(&t->mu);
        free(t);
        return 0uLL;
    }
    t->thread_started = true;

    pthread_mutex_lock(&g_tray_mu);
    LinuxTray *old = g_tray;
    g_tray = t;
    pthread_mutex_unlock(&g_tray_mu);

    if (old) {
        atomic_store_explicit(&old->stop, true, memory_order_release);
        if (old->thread_started) pthread_join(old->thread, NULL);
        free(old->icon_argb);
        pthread_mutex_destroy(&old->mu);
        free(old);
    }
    return t->handle;
}

uint64_t blood_ui_tray_set_tooltip(uint64_t handle, const uint8_t *tooltip, uint64_t tooltip_len) {
    if (handle == 0uLL) return 0uLL;
    pthread_mutex_lock(&g_tray_mu);
    LinuxTray *t = (g_tray && g_tray->handle == handle) ? g_tray : NULL;
    if (t) {
        pthread_mutex_lock(&t->mu);
        ui_utf8_clamp(t->tooltip, sizeof(t->tooltip), tooltip, tooltip_len);
        t->dirty_tooltip = true;
        pthread_mutex_unlock(&t->mu);
    }
    pthread_mutex_unlock(&g_tray_mu);
    return t ? 1uLL : 0uLL;
}

uint64_t blood_ui_tray_set_menu(uint64_t handle, const uint8_t *items_encoded, uint64_t items_len) {
    if (handle == 0uLL) return 0uLL;
    pthread_mutex_lock(&g_tray_mu);
    LinuxTray *t = (g_tray && g_tray->handle == handle) ? g_tray : NULL;
    if (t) {
        pthread_mutex_lock(&t->mu);
        t->item_n = parse_menu_items(items_encoded, items_len, t->items, TRAY_MAX_ITEMS);
        t->menu_rev++;
        t->dirty_menu = true;
        pthread_mutex_unlock(&t->mu);
    }
    pthread_mutex_unlock(&g_tray_mu);
    return t ? 1uLL : 0uLL;
}

uint64_t blood_ui_tray_poll(uint64_t handle, uint32_t *out, uint64_t out_cap) {
    if (handle == 0uLL || !out || out_cap < 2uLL) return 0uLL;
    uint64_t got = 0uLL;
    pthread_mutex_lock(&g_tray_mu);
    LinuxTray *t = (g_tray && g_tray->handle == handle) ? g_tray : NULL;
    if (t) {
        pthread_mutex_lock(&t->mu);
        if (t->ev_head != t->ev_tail) {
            out[0] = t->evs[t->ev_head].kind;
            out[1] = t->evs[t->ev_head].id;
            t->ev_head = (t->ev_head + 1u) % TRAY_EV_CAP;
            got = 1uLL;
        }
        pthread_mutex_unlock(&t->mu);
    }
    pthread_mutex_unlock(&g_tray_mu);
    return got;
}

void blood_ui_tray_close(uint64_t handle) {
    if (handle == 0uLL) return;
    pthread_mutex_lock(&g_tray_mu);
    LinuxTray *t = (g_tray && g_tray->handle == handle) ? g_tray : NULL;
    if (t) g_tray = NULL;
    pthread_mutex_unlock(&g_tray_mu);
    if (!t) return;
    atomic_store_explicit(&t->stop, true, memory_order_release);
    if (t->thread_started) pthread_join(t->thread, NULL);
    free(t->icon_argb);
    pthread_mutex_destroy(&t->mu);
    free(t);
}

// FORK PATCH: #28: Linux desktop notifications over D-Bus org.freedesktop.Notifications.
uint64_t blood_ui_notify(
    const uint8_t *app, uint64_t app_len,
    const uint8_t *title, uint64_t title_len,
    const uint8_t *body, uint64_t body_len
) {
    char app_s[128], title_s[256], body_s[1024];
    ui_utf8_clamp(app_s, sizeof(app_s), app, app_len);
    ui_utf8_clamp(title_s, sizeof(title_s), title, title_len);
    ui_utf8_clamp(body_s, sizeof(body_s), body, body_len);
    if (title_s[0] == '\0' && body_s[0] == '\0') return 0uLL;

    DBusError err;
    dbus_error_init(&err);
    DBusConnection *bus = dbus_bus_get_private(DBUS_BUS_SESSION, &err);
    if (!bus) {
        dbus_error_free(&err);
        return 0uLL;
    }
    dbus_connection_set_exit_on_disconnect(bus, FALSE);
    DBusMessage *m = dbus_message_new_method_call(
        "org.freedesktop.Notifications", "/org/freedesktop/Notifications",
        "org.freedesktop.Notifications", "Notify"
    );
    uint64_t ok = 0uLL;
    if (m) {
        const char *app_p = safe_dbus_str(app_s[0] ? app_s : "ShareX");
        uint32_t replaces_id = 0u;
        const char *icon = "";
        const char *sum_p = safe_dbus_str(title_s);
        const char *body_p = safe_dbus_str(body_s);
        int32_t timeout = -1;
        DBusMessageIter it, acts, hints;
        dbus_message_iter_init_append(m, &it);
        dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &app_p);
        dbus_message_iter_append_basic(&it, DBUS_TYPE_UINT32, &replaces_id);
        dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &icon);
        dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &sum_p);
        dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &body_p);
        dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "s", &acts);
        dbus_message_iter_close_container(&it, &acts);
        dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &hints);
        dbus_message_iter_close_container(&it, &hints);
        dbus_message_iter_append_basic(&it, DBUS_TYPE_INT32, &timeout);
        DBusMessage *rep = dbus_connection_send_with_reply_and_block(bus, m, 2000, &err);
        dbus_message_unref(m);
        if (rep) {
            ok = 1uLL;
            dbus_message_unref(rep);
        } else {
            dbus_error_free(&err);
        }
    }
    dbus_connection_close(bus);
    dbus_connection_unref(bus);
    return ok;
}

#elif UI_LINUX_HAS_SHELL
uint64_t blood_ui_tray_open(
    const uint8_t *id, uint64_t id_len,
    const uint8_t *title, uint64_t title_len,
    const uint8_t *tooltip, uint64_t tooltip_len,
    const uint8_t *icon_rgba, uint64_t icon_rgba_len,
    uint32_t icon_w, uint32_t icon_h
) {
    (void)id; (void)id_len; (void)title; (void)title_len; (void)tooltip; (void)tooltip_len;
    (void)icon_rgba; (void)icon_rgba_len; (void)icon_w; (void)icon_h;
    return 0uLL;
}
uint64_t blood_ui_tray_set_tooltip(uint64_t handle, const uint8_t *tooltip, uint64_t tooltip_len) {
    (void)handle; (void)tooltip; (void)tooltip_len; return 0uLL;
}
uint64_t blood_ui_tray_set_menu(uint64_t handle, const uint8_t *items_encoded, uint64_t items_len) {
    (void)handle; (void)items_encoded; (void)items_len; return 0uLL;
}
uint64_t blood_ui_tray_poll(uint64_t handle, uint32_t *out, uint64_t out_cap) {
    (void)handle; (void)out; (void)out_cap; return 0uLL;
}
void blood_ui_tray_close(uint64_t handle) { (void)handle; }
uint64_t blood_ui_notify(
    const uint8_t *app, uint64_t app_len,
    const uint8_t *title, uint64_t title_len,
    const uint8_t *body, uint64_t body_len
) {
    (void)app; (void)app_len; (void)title; (void)title_len; (void)body; (void)body_len;
    return 0uLL;
}
#endif
