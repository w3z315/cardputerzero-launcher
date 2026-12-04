// Bluetooth (included into settings.inc): BlueZ over D-Bus with sd-bus from libsystemd.so.0,
// loaded at run time (no -dev package, and the launcher still runs without it). BlueZ's D-Bus policy
// lets every local user talk to org.bluez, so nothing here needs root. Pairing uses our own
// org.bluez.Agent1 (KeyboardDisplay); it is registered only when pairing or visibility is used.
// Test hook: LAUNCHER_BT_BUS=session talks to tools/fake_bluez.py on a private session bus.
#include <dlfcn.h>

typedef struct sd_bus sd_bus;
typedef struct sd_bus_message sd_bus_message;
typedef struct sd_bus_slot sd_bus_slot;
typedef struct { const char *name, *message; int _need_free; } sd_bus_error;
typedef int (*sd_bus_message_handler_t)(sd_bus_message *m, void *userdata, sd_bus_error *ret_error);

static struct {
    int (*open_system)(sd_bus **), (*open_user)(sd_bus **);
    int (*get_fd)(sd_bus *), (*get_events)(sd_bus *), (*process)(sd_bus *, sd_bus_message **), (*flush)(sd_bus *);
    int (*call_method)(sd_bus *, const char *, const char *, const char *, const char *, sd_bus_error *, sd_bus_message **, const char *, ...);
    int (*set_property)(sd_bus *, const char *, const char *, const char *, const char *, sd_bus_error *, const char *, ...);
    int (*new_method_call)(sd_bus *, sd_bus_message **, const char *, const char *, const char *, const char *);
    int (*call_async)(sd_bus *, sd_bus_slot **, sd_bus_message *, sd_bus_message_handler_t, void *, uint64_t);
    int (*add_object)(sd_bus *, sd_bus_slot **, const char *, sd_bus_message_handler_t, void *);
    sd_bus_message *(*ref)(sd_bus_message *), *(*unref)(sd_bus_message *);
    int (*append)(sd_bus_message *, const char *, ...);
    int (*read)(sd_bus_message *, const char *, ...);
    int (*enter)(sd_bus_message *, char, const char *), (*exit)(sd_bus_message *);
    int (*peek)(sd_bus_message *, char *, const char **), (*skip)(sd_bus_message *, const char *);
    int (*is_method_call)(sd_bus_message *, const char *, const char *), (*is_error)(sd_bus_message *, const char *);
    const sd_bus_error *(*get_error)(sd_bus_message *);
    const char *(*get_member)(sd_bus_message *);
    int (*reply)(sd_bus_message *, const char *, ...);
    int (*reply_errorf)(sd_bus_message *, const char *, const char *, ...);
    void (*error_free)(sd_bus_error *);
} sd;
static sd_bus *bt_bus;
static int bt_tried;

#define BT_DEST "org.bluez"
#define BT_AGENT_PATH "/org/cardputerzero/launcher/agent"

static int bt_load(void)
{
    if (bt_bus) return 0;
    if (bt_tried) return -1;
    bt_tried = 1;
    void *h = dlopen("libsystemd.so.0", RTLD_NOW);
    if (!h) return -1;
#define L(f, n) if (!(*(void **)&sd.f = dlsym(h, n))) return -1
    L(open_system, "sd_bus_open_system"); L(open_user, "sd_bus_open_user"); L(get_fd, "sd_bus_get_fd");
    L(get_events, "sd_bus_get_events"); L(process, "sd_bus_process"); L(flush, "sd_bus_flush");
    L(call_method, "sd_bus_call_method"); L(set_property, "sd_bus_set_property");
    L(new_method_call, "sd_bus_message_new_method_call"); L(call_async, "sd_bus_call_async");
    L(add_object, "sd_bus_add_object"); L(ref, "sd_bus_message_ref"); L(unref, "sd_bus_message_unref");
    L(append, "sd_bus_message_append"); L(read, "sd_bus_message_read"); L(enter, "sd_bus_message_enter_container");
    L(exit, "sd_bus_message_exit_container"); L(peek, "sd_bus_message_peek_type"); L(skip, "sd_bus_message_skip");
    L(is_method_call, "sd_bus_message_is_method_call"); L(is_error, "sd_bus_message_is_method_error");
    L(get_error, "sd_bus_message_get_error"); L(get_member, "sd_bus_message_get_member");
    L(reply, "sd_bus_reply_method_return"); L(reply_errorf, "sd_bus_reply_method_errorf");
    L(error_free, "sd_bus_error_free");
#undef L
    const char *b = getenv("LAUNCHER_BT_BUS");
    if ((b && !strcmp(b, "session") ? sd.open_user : sd.open_system)(&bt_bus) < 0) { bt_bus = NULL; return -1; }
    return 0;
}

// ---- state from ObjectManager.GetManagedObjects ----
typedef struct { char path[96], addr[24], alias[64]; int has_name, paired, connected, trusted, rssi; } btdev_t;
static struct { int ok, powered, discoverable, discovering, blocked; char path[96], alias[64], addr[24]; } bta;
static btdev_t btd[40];
static int btd_n, bt_named_only_default = 1;
static char bt_busy_path[96];   // device with a running Connect/Pair

static int bt_named_only(void) { return g_cfg.bt_named_only < 0 ? bt_named_only_default : g_cfg.bt_named_only; }

static int rfkill_bt_blocked(void)   // /sys/class/rfkill/*/type == bluetooth, soft or hard blocked
{
    char p[300], q[600], v[32];
    int blocked = 0;
    DIR *d = opendir(sys_path("/sys/class/rfkill", p, sizeof p));
    struct dirent *e;
    while (d && (e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        snprintf(q, sizeof q, "%s/%s/type", p, e->d_name);
        read_line(q, v, sizeof v);
        if (strcmp(v, "bluetooth")) continue;
        snprintf(q, sizeof q, "%s/%s/soft", p, e->d_name); read_line(q, v, sizeof v); if (atoi(v)) blocked = 1;
        snprintf(q, sizeof q, "%s/%s/hard", p, e->d_name); read_line(q, v, sizeof v); if (atoi(v)) blocked = 2;
    }
    if (d) closedir(d);
    return blocked;
}

// read one variant into *i (b/n/q/i/u) or s (s/o); others are skipped
static void bt_variant(sd_bus_message *m, int *i, char *s, size_t cap)
{
    char t;
    const char *c;
    if (sd.peek(m, &t, &c) <= 0 || t != 'v') return;
    if (!c || strlen(c) != 1 || !strchr("bnqiuso", c[0])) { sd.skip(m, "v"); return; }
    sd.enter(m, 'v', c);
    if (c[0] == 's' || c[0] == 'o') { const char *x = ""; sd.read(m, c, &x); if (s) snprintf(s, cap, "%s", x); }
    else if (c[0] == 'b') { int v = 0; sd.read(m, "b", &v); if (i) *i = v; }
    else if (c[0] == 'n') { int16_t v = 0; sd.read(m, "n", &v); if (i) *i = v; }
    else if (c[0] == 'q') { uint16_t v = 0; sd.read(m, "q", &v); if (i) *i = v; }
    else { int32_t v = 0; sd.read(m, c, &v); if (i) *i = v; }
    sd.exit(m);
}

static void bt_refresh(void)
{
    bta.ok = 0; btd_n = 0;
    bta.blocked = rfkill_bt_blocked();
    if (bt_load()) return;
    sd_bus_error err = {0};
    sd_bus_message *rep = NULL;
    if (sd.call_method(bt_bus, BT_DEST, "/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects", &err, &rep, "") < 0) {
        sd.error_free(&err);
        return;
    }
    sd.enter(rep, 'a', "{oa{sa{sv}}}");
    while (sd.enter(rep, 'e', "oa{sa{sv}}") > 0) {
        const char *path = "";
        sd.read(rep, "o", &path);
        char opath[96];
        snprintf(opath, sizeof opath, "%s", path);
        sd.enter(rep, 'a', "{sa{sv}}");
        while (sd.enter(rep, 'e', "sa{sv}") > 0) {
            const char *ifc = "";
            sd.read(rep, "s", &ifc);
            int is_ad = !strcmp(ifc, "org.bluez.Adapter1"), is_dev = !strcmp(ifc, "org.bluez.Device1");
            btdev_t *dv = NULL;
            if (is_ad && !bta.ok) { bta.ok = 1; snprintf(bta.path, sizeof bta.path, "%s", opath); bta.alias[0] = 0; }
            else if (is_ad) is_ad = 0;   // only the first adapter
            if (is_dev && btd_n < (int)(sizeof btd / sizeof *btd)) {
                dv = &btd[btd_n++];
                memset(dv, 0, sizeof *dv);
                dv->rssi = -999;
                snprintf(dv->path, sizeof dv->path, "%s", opath);
            }
            sd.enter(rep, 'a', "{sv}");
            while (sd.enter(rep, 'e', "sv") > 0) {
                const char *k = "";
                sd.read(rep, "s", &k);
                char key[32];
                snprintf(key, sizeof key, "%s", k);
                if (is_ad) {
                    if (!strcmp(key, "Powered")) bt_variant(rep, &bta.powered, NULL, 0);
                    else if (!strcmp(key, "Discoverable")) bt_variant(rep, &bta.discoverable, NULL, 0);
                    else if (!strcmp(key, "Discovering")) bt_variant(rep, &bta.discovering, NULL, 0);
                    else if (!strcmp(key, "Alias")) bt_variant(rep, NULL, bta.alias, sizeof bta.alias);
                    else if (!strcmp(key, "Address")) bt_variant(rep, NULL, bta.addr, sizeof bta.addr);
                    else sd.skip(rep, "v");
                } else if (dv) {
                    char tmp[8];
                    if (!strcmp(key, "Address")) bt_variant(rep, NULL, dv->addr, sizeof dv->addr);
                    else if (!strcmp(key, "Alias")) bt_variant(rep, NULL, dv->alias, sizeof dv->alias);
                    else if (!strcmp(key, "Name")) { bt_variant(rep, NULL, tmp, sizeof tmp); dv->has_name = 1; }
                    else if (!strcmp(key, "Paired")) bt_variant(rep, &dv->paired, NULL, 0);
                    else if (!strcmp(key, "Connected")) bt_variant(rep, &dv->connected, NULL, 0);
                    else if (!strcmp(key, "Trusted")) bt_variant(rep, &dv->trusted, NULL, 0);
                    else if (!strcmp(key, "RSSI")) bt_variant(rep, &dv->rssi, NULL, 0);
                    else sd.skip(rep, "v");
                } else sd.skip(rep, "v");
                sd.exit(rep);
            }
            sd.exit(rep);
            sd.exit(rep);
            // devices of a second adapter are not shown
            if (dv && bta.ok && strncmp(dv->path, bta.path, strlen(bta.path))) btd_n--;
        }
        sd.exit(rep);
        sd.exit(rep);
    }
    sd.exit(rep);
    sd.unref(rep);
    // paired first (connected on top), then the others by signal strength
    for (int i = 1; i < btd_n; i++)
        for (int j = i; j > 0; j--) {
            btdev_t *a = &btd[j - 1], *b = &btd[j];
            int ka = a->paired * 2 + a->connected, kb = b->paired * 2 + b->connected;
            if (ka > kb || (ka == kb && a->rssi >= b->rssi)) break;
            btdev_t t = *a; *a = *b; *b = t;
        }
}

static int bt_set(const char *prop, int on)
{
    if (bt_load() || !bta.ok) return -1;
    sd_bus_error err = {0};
    int r = sd.set_property(bt_bus, BT_DEST, bta.path, "org.bluez.Adapter1", prop, &err, "b", on);
    if (r < 0 && err.message) show_toast(err.message);
    sd.error_free(&err);
    return r < 0 ? -1 : 0;
}

static int bt_simple(const char *path, const char *ifc, const char *method, const char *types, const char *arg)
{
    if (bt_load()) return -1;
    sd_bus_error err = {0};
    int r = types ? sd.call_method(bt_bus, BT_DEST, path, ifc, method, &err, NULL, types, arg)
                  : sd.call_method(bt_bus, BT_DEST, path, ifc, method, &err, NULL, "");
    if (r < 0) {
        char m[120];
        snprintf(m, sizeof m, "Bluetooth: %.90s", err.message ? err.message : "error");
        show_toast(m);
    }
    sd.error_free(&err);
    return r < 0 ? -1 : 0;
}

// ---- agent: BlueZ asks us for PINs and confirmations ----
enum { BA_NONE, BA_PIN, BA_PASSKEY, BA_CONFIRM, BA_AUTH, BA_SERVICE };
static struct { int kind; sd_bus_message *call; char dev[64]; unsigned passkey; } ag;
static int bt_agent_on;
static sd_bus_slot *bt_agent_slot;

static const char *bt_dev_name(const char *path, char *buf, size_t cap)
{
    for (int i = 0; i < btd_n; i++) if (!strcmp(btd[i].path, path)) { snprintf(buf, cap, "%s", btd[i].alias); return buf; }
    const char *s = strrchr(path, '/');
    snprintf(buf, cap, "%s", s ? s + 1 : path);
    return buf;
}

static void bt_agent_answer(int ok, const char *text)   // the user's answer to ag.kind
{
    if (!ag.call) { ag.kind = BA_NONE; return; }
    if (!ok) sd.reply_errorf(ag.call, "org.bluez.Error.Rejected", "rejected");
    else if (ag.kind == BA_PIN) sd.reply(ag.call, "s", text ? text : "");
    else if (ag.kind == BA_PASSKEY) sd.reply(ag.call, "u", (uint32_t)strtoul(text ? text : "0", NULL, 10));
    else sd.reply(ag.call, "");
    sd.unref(ag.call);
    ag.call = NULL;
    ag.kind = BA_NONE;
}

static void bt_agent_show(void);   // in settings.inc: opens the dialog for ag.kind

static int bt_agent_handler(sd_bus_message *m, void *u, sd_bus_error *e)
{
    (void)u; (void)e;
    const char *mem = sd.get_member(m);
    if (!mem || !sd.is_method_call(m, "org.bluez.Agent1", NULL)) return 0;
    const char *dev = "";
    char name[64];
    if (!strcmp(mem, "Release")) { bt_agent_on = 0; return sd.reply(m, ""); }
    if (!strcmp(mem, "Cancel")) {
        if (ag.call) { sd.unref(ag.call); ag.call = NULL; }
        ag.kind = BA_NONE;
        show_toast("Pairing cancelled");
        bt_agent_show();
        return sd.reply(m, "");
    }
    if (!strcmp(mem, "DisplayPinCode") || !strcmp(mem, "DisplayPasskey")) {
        char msg[120];
        if (mem[7] == 'P' && mem[8] == 'i') { const char *pin = ""; sd.read(m, "os", &dev, &pin); snprintf(msg, sizeof msg, "Enter on the other device: %s", pin); }
        else { uint32_t pk = 0; uint16_t ent = 0; sd.read(m, "ouq", &dev, &pk, &ent); snprintf(msg, sizeof msg, "Enter on the other device: %06u", pk); }
        show_toast(msg);
        return sd.reply(m, "");
    }
    int kind = !strcmp(mem, "RequestPinCode") ? BA_PIN : !strcmp(mem, "RequestPasskey") ? BA_PASSKEY
             : !strcmp(mem, "RequestConfirmation") ? BA_CONFIRM : !strcmp(mem, "RequestAuthorization") ? BA_AUTH
             : !strcmp(mem, "AuthorizeService") ? BA_SERVICE : BA_NONE;
    if (kind == BA_NONE) return sd.reply_errorf(m, "org.bluez.Error.Rejected", "unknown");
    if (ag.call) return sd.reply_errorf(m, "org.bluez.Error.Rejected", "busy");
    uint32_t pk = 0;
    if (kind == BA_CONFIRM) sd.read(m, "ou", &dev, &pk);
    else sd.read(m, "o", &dev);
    if (kind == BA_SERVICE) {   // services of an already paired device: allowed, as for a trusted device
        for (int i = 0; i < btd_n; i++) if (!strcmp(btd[i].path, dev) && btd[i].paired) return sd.reply(m, "");
    }
    ag.kind = kind;
    ag.passkey = pk;
    ag.call = sd.ref(m);
    snprintf(ag.dev, sizeof ag.dev, "%s", bt_dev_name(dev, name, sizeof name));
    bt_agent_show();
    return 1;
}

static int bt_agent_register(void)
{
    if (bt_agent_on) return 0;
    if (bt_load()) return -1;
    if (!bt_agent_slot && sd.add_object(bt_bus, &bt_agent_slot, BT_AGENT_PATH, bt_agent_handler, NULL) < 0) return -1;
    sd_bus_error err = {0};
    int r = sd.call_method(bt_bus, BT_DEST, "/org/bluez", "org.bluez.AgentManager1", "RegisterAgent", &err, NULL, "os",
                           BT_AGENT_PATH, "KeyboardDisplay");
    sd.error_free(&err);
    if (r < 0) return -1;
    sd.call_method(bt_bus, BT_DEST, "/org/bluez", "org.bluez.AgentManager1", "RequestDefaultAgent", &err, NULL, "o", BT_AGENT_PATH);
    sd.error_free(&err);
    bt_agent_on = 1;
    return 0;
}

// ---- long calls (Connect, Pair) run asynchronously; the answer arrives in bt_done ----
static int bt_done(sd_bus_message *m, void *u, sd_bus_error *e)
{
    (void)e;
    const char *what = u;
    char msg[140];
    if (sd.is_error(m, NULL)) {
        const sd_bus_error *er = sd.get_error(m);
        const char *n = er && er->name ? er->name : "", *t = er && er->message ? er->message : "error";
        if (strstr(n, "AlreadyConnected") || strstr(n, "AlreadyExists")) snprintf(msg, sizeof msg, "%s: already done", what);
        else if (strstr(n, "AuthenticationRejected") || strstr(n, "AuthenticationCanceled") || strstr(n, "Rejected"))
            snprintf(msg, sizeof msg, "%s: rejected", what);
        else snprintf(msg, sizeof msg, "%s failed: %.80s", what, t);
    } else {
        snprintf(msg, sizeof msg, "%s", !strcmp(what, "Connect") ? "Connected" : !strcmp(what, "Pair") ? "Paired" : what);
        if (!strcmp(what, "Pair") && bt_busy_path[0]) {   // trust and connect, as the old launcher does
            sd_bus_error err = {0};
            sd.set_property(bt_bus, BT_DEST, bt_busy_path, "org.bluez.Device1", "Trusted", &err, "b", 1);
            sd.error_free(&err);
            sd_bus_message *c = NULL;
            if (sd.new_method_call(bt_bus, &c, BT_DEST, bt_busy_path, "org.bluez.Device1", "Connect") >= 0) {
                sd.call_async(bt_bus, NULL, c, bt_done, (void *)"Connect", 35000000ULL);
                sd.unref(c);
                show_toast("Paired · connecting …");
                return 1;
            }
        }
    }
    bt_busy_path[0] = 0;
    show_toast(msg);
    bt_refresh();
    if (mode == M_SETTINGS) build_settings();
    return 1;
}

static int bt_async(const char *path, const char *method, const char *what, uint64_t usec)
{
    if (bt_load()) return -1;
    sd_bus_message *c = NULL;
    if (sd.new_method_call(bt_bus, &c, BT_DEST, path, "org.bluez.Device1", method) < 0) return -1;
    int r = sd.call_async(bt_bus, NULL, c, bt_done, (void *)what, usec);
    sd.unref(c);
    if (r >= 0) snprintf(bt_busy_path, sizeof bt_busy_path, "%s", path);
    return r < 0 ? -1 : 0;
}

// main loop hooks
static int bt_fd(short *events)
{
    if (!bt_bus) return -1;
    int ev = sd.get_events(bt_bus);
    *events = (short)(ev < 0 ? POLLIN : ev);
    return sd.get_fd(bt_bus);
}
static int bt_process(void)   // 1 when something arrived
{
    if (!bt_bus) return 0;
    int any = 0;
    while (sd.process(bt_bus, NULL) > 0) any = 1;
    return any;
}
