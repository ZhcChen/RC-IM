/* 应用后端的真实核心实现：逐个转调 chatly_core.h（见 backend.h）。 */
#include "backend.h"

#include <string.h>

#define C(core) ((cc_core *)(core))

static size_t poll_events(void *core, const cc_event **out) { return cc_events_poll(C(core), out); }
static void session(void *core, cc_session_info *out) { cc_session_get(C(core), out); }
static cc_req login(void *core, const char *a, const char *p) { return cc_auth_login(C(core), a, p); }
static cc_req reg(void *core, const char *a, const char *p, const char *n) { return cc_auth_register(C(core), a, p, n); }
static cc_req logout(void *core) { return cc_auth_logout(C(core)); }
static cc_req end_passive(void *core, int reason) { return cc_auth_end_passive(C(core), reason); }
static int ws_start(void *core) { return cc_ws_start(C(core)); }
static void ws_status(void *core, int ch, cc_ws_status *out) { cc_ws_status_get(C(core), ch, out); }
static cc_req agreement_load(void *core) { return cc_agreement_load(C(core)); }
static int agreement_set(void *core, const char *fp, bool agreed) { return cc_agreement_set(C(core), fp, agreed); }
static int qr_start(void *core) { return cc_qr_login_start(C(core)); }
static void qr_cancel(void *core) { cc_qr_login_cancel(C(core)); }
static int qr_retry(void *core) { return cc_qr_login_retry(C(core)); }
static void qr_status(void *core, cc_qr_login_status *out) { cc_qr_login_status_get(C(core), out); }
static size_t rem_list(void *core, cc_remembered_account *out, size_t cap) { return cc_remembered_list(C(core), out, cap); }
static int rem_record(void *core, const char *a, const char *n, const char *av) { return cc_remembered_record(C(core), a, n, av); }
static int rem_forget(void *core, const char *a) { return cc_remembered_forget(C(core), a); }
static int rem_pref(void *core) { return cc_remember_password_pref(C(core)); }
static int rem_set_pref(void *core, bool on) { return cc_remember_password_set_pref(C(core), on); }
static bool pw_has(void *core, const char *a) { return cc_remembered_password_has(C(core), a); }
static bool pw_get(void *core, const char *a, char *out, size_t cap) { return cc_remembered_password_get(C(core), a, out, cap); }
static int pw_save(void *core, const char *a, const char *p) { return cc_remembered_password_save(C(core), a, p); }
static int pw_clear(void *core, const char *a) { return cc_remembered_password_clear(C(core), a); }
static void prefs_get(void *core, cc_app_prefs *out) { cc_prefs_get(C(core), out); }
static int prefs_set(void *core, const cc_app_prefs *in) { return cc_prefs_set(C(core), in); }
static void upd_status(void *core, cc_update_status *out) { cc_update_status_get(C(core), out); }
static cc_req upd_check(void *core) { return cc_update_check(C(core)); }
static cc_req upd_download(void *core) { return cc_update_download(C(core)); }
static bool upd_cancel(void *core) { return cc_update_cancel(C(core)); }
static cc_req diag_api(void *core, const char *path) { return cc_diag_api_get(C(core), path, NULL); }
static int edition(void *core) { return cc_app_edition(C(core)); }

void backend_from_core(app_backend *out, cc_core *core) {
    memset(out, 0, sizeof *out);
    out->core = core;
    out->poll_events = poll_events;
    out->session = session;
    out->login = login;
    out->register_account = reg;
    out->logout = logout;
    out->end_passive = end_passive;
    out->ws_start = ws_start;
    out->ws_status = ws_status;
    out->agreement_load = agreement_load;
    out->agreement_set = agreement_set;
    out->qr_start = qr_start;
    out->qr_cancel = qr_cancel;
    out->qr_retry = qr_retry;
    out->qr_status = qr_status;
    out->remembered_list = rem_list;
    out->remembered_record = rem_record;
    out->remembered_forget = rem_forget;
    out->remember_pref = rem_pref;
    out->remember_set_pref = rem_set_pref;
    out->password_has = pw_has;
    out->password_get = pw_get;
    out->password_save = pw_save;
    out->password_clear = pw_clear;
    out->prefs_get = prefs_get;
    out->prefs_set = prefs_set;
    out->update_status = upd_status;
    out->update_check = upd_check;
    out->update_download = upd_download;
    out->update_cancel = upd_cancel;
    out->diag_api = diag_api;
    out->edition = edition;
}
