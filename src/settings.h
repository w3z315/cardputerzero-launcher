// Settings: shared between settings.c (pages, keys, drawing), net.c (nmcli), system.c (updates, time,
// ports, sudo) and bt.c (BlueZ), and what main.c and checks.c need of them.
#pragma once
#include "ui.h"

// ---- settings.c ----
enum { SR_HEAD, SR_VALUE, SR_PAGE, SR_ACTION, SR_INFO, SR_TEXT };   // TEXT: a line of a paragraph
enum { P_MAIN, P_DISPLAY, P_SOUND, P_LOOK, P_APPS, P_FAVS, P_TABS, P_TAB_EDIT, P_TAB_APPS, P_HIDDEN, P_CATS, P_INFO, P_NET, P_WIFI, P_SAVED, P_SYSTEM, P_UPDATES, P_TIME, P_TZ, P_ADBINFO, P_BT, P_BTSCAN, P_LICENSES, P_N };
extern const char *const PAGE_TITLE[P_N];
enum {
    I_NONE, I_PAGE, I_BRIGHT, I_DARK, I_DIMT, I_LOCKMODE, I_OFFT, I_LOCKNOW, I_VOL, I_MUTE, I_SINK, I_SOUNDS,
    I_WALL, I_LOCKPIC, I_ACCENT, I_WALLDIM, I_COLS, I_ROWS, I_TSTYLE, I_TLABELS, I_TDIGITS, I_STARTTAB, I_RESET_LOOK, I_GRID_PREVIEW,
    I_FILL, I_SORT, I_FAVSLOT, I_HIDE, I_CAT, I_TAB_ADD, I_TAB_OPEN, I_TAB_RENAME, I_TAB_VIS, I_TAB_POS, I_TAB_APP, I_TAB_DEL, I_TAB_RESET,
    I_RESET_PICKS, I_RESET_COUNTS,
    I_HELP, I_OLD, I_BLOFF, I_WIFI_ON, I_WIFI_NET, I_RESCAN, I_DISCONNECT, I_SAVED, I_HIDDEN_JOIN, I_ETH,
    I_NTP, I_EXT5V, I_GROVE5V, I_REBOOT, I_POWEROFF, I_TSET, I_TAPPLY, I_TZ, I_UPD_CHECK, I_UPD_RUN, I_ADB, I_BATTOFF,
    I_BT_POWER, I_BT_DISC, I_BT_NAME, I_BT_NAMED, I_BT_DEV, I_BT_REMOVE, I_BT_SCAN, I_BT_RESET, I_BT_RESCAN, I_BT_PAIR, I_BT_AGENT
};
typedef struct { int type, id, arg; char label[64], value[96]; } srow_t;
extern srow_t st_rows[600];
extern int st_n, st_page, st_sel, st_confirm, st_preview;
// text entry (Wi-Fi password, hidden SSID, Bluetooth, custom tab names): masked for passwords, TAB toggles
enum { TI_NONE, TI_PW, TI_HSSID, TI_HPW, TI_SUDO, TI_BTNAME, TI_BTPIN, TI_CAT_ADD, TI_CAT_RENAME };
extern int ti_purpose, ti_show;
extern char ti_buf[64], ti_ssid[64];
extern int g_no_preload;
void open_settings(int page);
void st_go(int page);
int st_back(void);   // 0 when leaving the settings
void build_settings(void);
void st_busy(const char *what);
void st_loading(int page, const char *what);
void st_invalidate_controls(void);
void st_cache_sound(int vol, int muted);
int settings_preloading(void);
void settings_preload_shutdown(void);
void key_settings(int code, int repeat);
void draw_settings(void);
void settings_hints(void);
int settings_tick(void);
void add_setting_hits(void);
void open_setting_hit(int k);
void draw_setting_hit(int k, int y);
void bt_agent_show(void);   // BlueZ asks (or stopped asking): show or close the dialog

// ---- net.c: Wi-Fi and Ethernet through nmcli ----
typedef struct { char ssid[64], sec[32], uuid[40]; int signal, inuse, saved; } wifi_t;
extern wifi_t nw_list[32], nw_saved[16];
extern int nw_n, nw_nsaved;
typedef struct { char conn[64], ip[48], gw[48], dns[48], state[32]; int wifi_on; } netinfo_t;
int nm_run(const char *const *args, char *out, size_t cap, int timeout_ms);
void nm_load_saved(void);
void nm_scan(int rescan);
void nm_info(netinfo_t *ni);
int nm_eth_state(char *out, size_t cap);
int nm_connect(const char *ssid, const char *pw, int hidden, char *msg, size_t cap);

// ---- system.c: updates, date and time, 5 V outputs, sudo actions ----
const char *sys_path(const char *p, char *buf, size_t cap);
int sys_run(const char *bin, const char *const args[], char *out, size_t cap, int timeout_ms);
typedef struct { char pkg[64], repo[48], prefix[64], have[48], avail[48]; int state; } upd_t;   // state: 0 ?, 1 current, 2 newer, -1 check failed
extern upd_t upd[24];
extern int upd_n, upd_loaded, upd_checked, upd_newer, lch_state;
extern char upd_when[16], al_version[48], lch_avail[48];
void upd_load(void);
void upd_check(void);
int upd_status(char *txt, size_t cap);
typedef struct { int ok, ntp, ntp_sync, ext5v, grove5v, adb_active, adb_enabled; char tz[48]; } sysinfo_t;
extern sysinfo_t sy;
int led_set(const char *name, int on);
void sys_fetch(sysinfo_t *dst);
void sys_refresh(void);
enum { SU_NONE, SU_NTP_ON, SU_NTP_OFF, SU_SETTIME, SU_SETTZ, SU_ADB_ON, SU_ADB_OFF };
extern int su_pending;
extern struct tm st_tm;   // the time being set on P_TIME
extern char st_tz_pick[48];   // the time zone being set on P_TZ
void su_exec(const char *pw);
void su_start(int what);
int batt_poweroff(void);
void fmt_now(char *out, size_t cap);

// ---- bt.c: Bluetooth through BlueZ over D-Bus ----
typedef struct { char path[96], addr[24], alias[64]; int has_name, paired, connected, trusted, rssi; } btdev_t;
typedef struct { int ok, powered, discoverable, discovering, blocked; char path[96], alias[64], addr[24]; } btadapter_t;
extern btadapter_t bta;
extern btdev_t btd[40];
extern int btd_n;
extern char bt_busy_path[96];   // device with a running Connect/Pair
enum { BA_NONE, BA_PIN, BA_PASSKEY, BA_CONFIRM, BA_AUTH, BA_SERVICE };
typedef struct { int kind; struct sd_bus_message *call; char dev[64]; unsigned passkey; } btagent_t;
extern btagent_t ag;
int bt_named_only(void);
void bt_refresh(void);
int bt_set(const char *prop, int on);
int bt_set_alias(const char *name);   // -1 when Bluetooth is not available
int bt_simple(const char *path, const char *ifc, const char *method, const char *types, const char *arg);
int bt_async(const char *path, const char *method, const char *what, uint64_t usec);
int bt_agent_register(void);
void bt_agent_answer(int ok, const char *text);
int bt_fd(short *events);
int bt_process(void);
