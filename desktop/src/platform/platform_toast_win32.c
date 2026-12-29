/* Windows Toast 通知（022 T052）：只用系统 WinRT（combase.dll 运行时加载），C 里手写所需接口的虚表，零第三方依赖。
 *
 * 接口 IID 与方法顺序取自 Windows 自带元数据（C:\Windows\System32\WinMetadata\Windows.UI.winmd / Windows.Data.winmd，
 * Windows CI 上用反射按 MetadataToken 顺序读出）；泛型委托 TypedEventHandler<ToastNotification, …> 的 IID 按 WinRT
 * 参数化接口规则（SHA-1 + pinterface 签名）计算后核对。
 *
 * 流程：
 * - plat__shell_prelaunch：SetCurrentProcessExplicitAppUserModelID（任务栏分组与 Toast 归属同一个 AUMID）。
 * - plat_shell_start：取 ToastNotificationManager 工厂，CreateToastNotifier(AUMID)，读 Setting 得到授权状态
 *   （plat_toast_auth_from_setting）。不写注册表。
 * - plat_notify_request_auth（登录后一次）：未登记时写 HKCU\Software\Classes\AppUserModelId\<AUMID>
 *   （DisplayName、IconUri = assets\app_icon.ico），再读 Setting。Windows 没有授权弹框。
 * - 投递：XmlDocument.LoadXml(plat_toast_xml) → ToastNotification，Tag = id 散列、Group = thread 散列（系统限 64 字符；
 *   同 id 再发会替换），登记 Activated / Failed 委托后 Show。最近 32 条保活（委托随之保留），更早的注销委托并释放。
 * - 点击：Activated 在系统线程池回调，委托里复制的 id / thread 交给 plat_notify_post_click（平台恢复窗口后回调界面）。
 *   只对本进程仍保活（最近 32 条、plat__win_toast_stop 之前）的 Toast 有效：被淘汰的、stop 之后的、进程已退出时的点击
 *   不会回调到本进程，所以不会跳到对应会话。注册表只写了 DisplayName / IconUri，没有 CustomActivator（COM 激活器 CLSID）；
 *   安装包（packaging/windows/chatly.iss，T062）会创建带同一 AUMID 的开始菜单快捷方式（`System.AppUserModel.ID`），
 *   进程不在时点击 Toast 预期由系统按该快捷方式启动程序（只拉起、不带点击参数，不跳会话），这一行为未在真机验证；
 *   带 ToastActivatorCLSID 的快捷方式 + COM 激活器（能拿到点击参数、跳到会话）没有实现，另行评估。
 * - Failed：只置位并投递 PLAT_EV_NOTIFY_AUTH_CHANGED，下一次在界面线程取授权时重新读 Setting。
 * - plat_notify_remove_all：History.Clear(AUMID)。 */
#define WIN32_LEAN_AND_MEAN
#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>
#include <objbase.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform_win_dll.h"
#include "paths.h"
#include "platform_shell_internal.h"

/* ---------------- WinRT 最小声明 ---------------- */

typedef void *hstr; /* HSTRING */
typedef struct { int64_t value; } ev_token; /* EventRegistrationToken */

typedef HRESULT(WINAPI *create_str_fn)(const WCHAR *, UINT32, hstr *);
typedef HRESULT(WINAPI *delete_str_fn)(hstr);
typedef HRESULT(WINAPI *get_factory_fn)(hstr, REFIID, void **);
typedef HRESULT(WINAPI *activate_fn)(hstr, void **);
typedef HRESULT(WINAPI *set_aumid_fn)(PCWSTR);

#define INSP(T)                                                                  \
    HRESULT(STDMETHODCALLTYPE *QueryInterface)(T *, REFIID, void **);            \
    ULONG(STDMETHODCALLTYPE *AddRef)(T *);                                       \
    ULONG(STDMETHODCALLTYPE *Release)(T *);                                      \
    HRESULT(STDMETHODCALLTYPE *GetIids)(T *, ULONG *, IID **);                   \
    HRESULT(STDMETHODCALLTYPE *GetRuntimeClassName)(T *, hstr *);                \
    HRESULT(STDMETHODCALLTYPE *GetTrustLevel)(T *, int *);

typedef struct rt_obj rt_obj;
struct rt_obj_vt { INSP(rt_obj) };
struct rt_obj { const struct rt_obj_vt *v; };

typedef struct tn_toast tn_toast;
typedef struct tn_notifier tn_notifier;
typedef struct tn_history tn_history;
typedef struct toast_handler toast_handler;

/* IToastNotificationManagerStatics */
typedef struct tn_mgr tn_mgr;
struct tn_mgr_vt {
    INSP(tn_mgr)
    HRESULT(STDMETHODCALLTYPE *CreateToastNotifier)(tn_mgr *, tn_notifier **);
    HRESULT(STDMETHODCALLTYPE *CreateToastNotifierWithId)(tn_mgr *, hstr, tn_notifier **);
    HRESULT(STDMETHODCALLTYPE *GetTemplateContent)(tn_mgr *, int, rt_obj **);
};
struct tn_mgr { const struct tn_mgr_vt *v; };

/* IToastNotificationManagerStatics2 */
typedef struct tn_mgr2 tn_mgr2;
struct tn_mgr2_vt {
    INSP(tn_mgr2)
    HRESULT(STDMETHODCALLTYPE *get_History)(tn_mgr2 *, tn_history **);
};
struct tn_mgr2 { const struct tn_mgr2_vt *v; };

/* IToastNotifier */
struct tn_notifier_vt {
    INSP(tn_notifier)
    HRESULT(STDMETHODCALLTYPE *Show)(tn_notifier *, tn_toast *);
    HRESULT(STDMETHODCALLTYPE *Hide)(tn_notifier *, tn_toast *);
    HRESULT(STDMETHODCALLTYPE *get_Setting)(tn_notifier *, int *);
    HRESULT(STDMETHODCALLTYPE *AddToSchedule)(tn_notifier *, rt_obj *);
    HRESULT(STDMETHODCALLTYPE *RemoveFromSchedule)(tn_notifier *, rt_obj *);
    HRESULT(STDMETHODCALLTYPE *GetScheduledToastNotifications)(tn_notifier *, rt_obj **);
};
struct tn_notifier { const struct tn_notifier_vt *v; };

/* IToastNotificationFactory */
typedef struct tn_factory tn_factory;
struct tn_factory_vt {
    INSP(tn_factory)
    HRESULT(STDMETHODCALLTYPE *CreateToastNotification)(tn_factory *, rt_obj *, tn_toast **);
};
struct tn_factory { const struct tn_factory_vt *v; };

/* IToastNotification */
struct tn_toast_vt {
    INSP(tn_toast)
    HRESULT(STDMETHODCALLTYPE *get_Content)(tn_toast *, rt_obj **);
    HRESULT(STDMETHODCALLTYPE *put_ExpirationTime)(tn_toast *, rt_obj *);
    HRESULT(STDMETHODCALLTYPE *get_ExpirationTime)(tn_toast *, rt_obj **);
    HRESULT(STDMETHODCALLTYPE *add_Dismissed)(tn_toast *, void *, ev_token *);
    HRESULT(STDMETHODCALLTYPE *remove_Dismissed)(tn_toast *, ev_token);
    HRESULT(STDMETHODCALLTYPE *add_Activated)(tn_toast *, toast_handler *, ev_token *);
    HRESULT(STDMETHODCALLTYPE *remove_Activated)(tn_toast *, ev_token);
    HRESULT(STDMETHODCALLTYPE *add_Failed)(tn_toast *, toast_handler *, ev_token *);
    HRESULT(STDMETHODCALLTYPE *remove_Failed)(tn_toast *, ev_token);
};
struct tn_toast { const struct tn_toast_vt *v; };

/* IToastNotification2 */
typedef struct tn_toast2 tn_toast2;
struct tn_toast2_vt {
    INSP(tn_toast2)
    HRESULT(STDMETHODCALLTYPE *put_Tag)(tn_toast2 *, hstr);
    HRESULT(STDMETHODCALLTYPE *get_Tag)(tn_toast2 *, hstr *);
    HRESULT(STDMETHODCALLTYPE *put_Group)(tn_toast2 *, hstr);
    HRESULT(STDMETHODCALLTYPE *get_Group)(tn_toast2 *, hstr *);
    HRESULT(STDMETHODCALLTYPE *put_SuppressPopup)(tn_toast2 *, unsigned char);
    HRESULT(STDMETHODCALLTYPE *get_SuppressPopup)(tn_toast2 *, unsigned char *);
};
struct tn_toast2 { const struct tn_toast2_vt *v; };

/* IToastNotificationHistory */
struct tn_history_vt {
    INSP(tn_history)
    HRESULT(STDMETHODCALLTYPE *RemoveGroup)(tn_history *, hstr);
    HRESULT(STDMETHODCALLTYPE *RemoveGroupWithId)(tn_history *, hstr, hstr);
    HRESULT(STDMETHODCALLTYPE *RemoveGroupedTagWithId)(tn_history *, hstr, hstr, hstr);
    HRESULT(STDMETHODCALLTYPE *RemoveGroupedTag)(tn_history *, hstr, hstr);
    HRESULT(STDMETHODCALLTYPE *Remove)(tn_history *, hstr);
    HRESULT(STDMETHODCALLTYPE *Clear)(tn_history *);
    HRESULT(STDMETHODCALLTYPE *ClearWithId)(tn_history *, hstr);
};
struct tn_history { const struct tn_history_vt *v; };

/* IXmlDocumentIO */
typedef struct xml_io xml_io;
struct xml_io_vt {
    INSP(xml_io)
    HRESULT(STDMETHODCALLTYPE *LoadXml)(xml_io *, hstr);
    HRESULT(STDMETHODCALLTYPE *LoadXmlWithSettings)(xml_io *, hstr, rt_obj *);
    HRESULT(STDMETHODCALLTYPE *SaveToFileAsync)(xml_io *, rt_obj *, rt_obj **);
};
struct xml_io { const struct xml_io_vt *v; };

static const IID IID_unknown = { 0x00000000, 0x0000, 0x0000, { 0xc0, 0, 0, 0, 0, 0, 0, 0x46 } };
static const IID IID_agile = { 0x94ea2b94, 0xe9cc, 0x49e0, { 0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90 } };
static const IID IID_mgr = { 0x50ac103f, 0xd235, 0x4598, { 0xbb, 0xef, 0x98, 0xfe, 0x4d, 0x1a, 0x3a, 0xd4 } };
static const IID IID_mgr2 = { 0x7ab93c52, 0x0e48, 0x4750, { 0xba, 0x9d, 0x1a, 0x41, 0x13, 0x98, 0x18, 0x47 } };
static const IID IID_factory = { 0x04124b20, 0x82c6, 0x4229, { 0xb1, 0x09, 0xfd, 0x9e, 0xd4, 0x66, 0x2b, 0x53 } };
static const IID IID_toast2 = { 0x9dfb9fd1, 0x143a, 0x490e, { 0x90, 0xbf, 0xb9, 0xfb, 0xa7, 0x13, 0x2d, 0xe7 } };
static const IID IID_xml_io = { 0x6cd0e74e, 0xee65, 0x4489, { 0x9e, 0xbf, 0xca, 0x43, 0xe8, 0x7b, 0xa6, 0x37 } };
static const IID IID_xml_doc = { 0xf7f3a506, 0x1e87, 0x42d6, { 0xbc, 0xfb, 0xb8, 0xc8, 0x09, 0xfa, 0x54, 0x94 } };
/* TypedEventHandler<ToastNotification, Object> / <ToastNotification, ToastFailedEventArgs> */
static const IID IID_on_activated = { 0xab54de2d, 0x97d9, 0x5528, { 0xb6, 0xad, 0x10, 0x5a, 0xfe, 0x15, 0x65, 0x30 } };
static const IID IID_on_failed = { 0x95e3e803, 0xc969, 0x5e3a, { 0x97, 0x53, 0xea, 0x2a, 0xd2, 0x2a, 0x9a, 0x33 } };

/* ---------------- 状态 ---------------- */

enum { KEEP_MAX = 32 };

typedef struct kept_toast {
    tn_toast *toast;
    toast_handler *on_act, *on_fail;
    ev_token t_act, t_fail;
    char tag[17];
} kept_toast;

static struct {
    bool loaded;
    HMODULE combase;
    create_str_fn create_str;
    delete_str_fn delete_str;
    get_factory_fn get_factory;
    activate_fn activate;
    tn_mgr *mgr;
    tn_factory *factory;
    tn_notifier *notifier;
    int setting;
    volatile LONG auth;
    volatile LONG failed_pending;
    volatile LONG last_hr;
    volatile LONG activations, failures;
    long setting_reads;
    kept_toast kept[KEEP_MAX];
    int kept_n;
    char aumid[128];
    bool aumid_set;
    bool com_owned;          /* 本模块的 CoInitializeEx 成功过（S_OK / S_FALSE），plat__win_toast_stop 配对 CoUninitialize */
    int test_fail_step;      /* 测试：open_notifier 在第几步假装失败（0 不注入；1 Manager 工厂、2 ToastNotification 工厂、3 Notifier） */
} T = { .setting = -1, .auth = PLAT_NOTIFY_AUTH_UNKNOWN, .last_hr = 1 };

/* com.redcode.chatly[.<版本后缀>][.dev]：三种编译版本（plat_set_app_identity，T060）各自登记显示名；
 * Debug 与 Release 数据目录不同，通知归属也分开 */
static const char *default_aumid(void) {
    static char id[96];
    const char *sfx = plat_app_id_suffix();
#ifdef NDEBUG
    snprintf(id, sizeof id, "com.redcode.chatly%s%s", *sfx ? "." : "", sfx);
#else
    snprintf(id, sizeof id, "com.redcode.chatly%s%s.dev", *sfx ? "." : "", sfx);
#endif
    return id;
}

void plat__win_toast_set_aumid(const char *utf8) {
    snprintf(T.aumid, sizeof T.aumid, "%s", utf8 && *utf8 ? utf8 : default_aumid());
    T.aumid_set = true;
}

const char *plat__win_toast_aumid(void) {
    if (!T.aumid_set) plat__win_toast_set_aumid(NULL);
    return T.aumid;
}

static bool widen_to(const char *s, wchar_t *out, int cap) {
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, out, cap) > 0;
}

static void note(HRESULT hr) { InterlockedExchange(&T.last_hr, (LONG)hr); }

static bool load(void) {
    if (T.loaded) return T.combase != NULL;
    T.loaded = true;
    T.combase = plat_win_load_system_dll(L"combase.dll");
    if (!T.combase) return false;
    T.create_str = (create_str_fn)(void *)GetProcAddress(T.combase, "WindowsCreateString");
    T.delete_str = (delete_str_fn)(void *)GetProcAddress(T.combase, "WindowsDeleteString");
    T.get_factory = (get_factory_fn)(void *)GetProcAddress(T.combase, "RoGetActivationFactory");
    T.activate = (activate_fn)(void *)GetProcAddress(T.combase, "RoActivateInstance");
    if (!T.create_str || !T.delete_str || !T.get_factory || !T.activate) {
        FreeLibrary(T.combase);
        T.combase = NULL;
        return false;
    }
    return true;
}

static hstr mkstr(const wchar_t *w) {
    hstr h = NULL;
    if (FAILED(T.create_str(w, (UINT32)wcslen(w), &h))) return NULL;
    return h;
}

static hstr mkstr8(const char *s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0) return NULL;
    wchar_t *w = malloc(sizeof(wchar_t) * (size_t)n);
    if (!w) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    hstr h = mkstr(w);
    free(w);
    return h;
}

static void freestr(hstr h) { if (h) T.delete_str(h); }

/* 界面线程：COM 已由别处初始化过（STA / MTA）都沿用。本模块只初始化一次（open_notifier 失败重进不再加计数），
 * S_OK / S_FALSE 时记下，plat__win_toast_stop 配对 CoUninitialize；RPC_E_CHANGED_MODE 表示已是 MTA，不计数。 */
static void ensure_com(void) {
    if (T.com_owned) return;
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    T.com_owned = SUCCEEDED(hr);
}

/* ---------------- 委托对象（Activated / Failed） ---------------- */

struct handler_vt {
    HRESULT(STDMETHODCALLTYPE *QueryInterface)(toast_handler *, REFIID, void **);
    ULONG(STDMETHODCALLTYPE *AddRef)(toast_handler *);
    ULONG(STDMETHODCALLTYPE *Release)(toast_handler *);
    HRESULT(STDMETHODCALLTYPE *Invoke)(toast_handler *, void *sender, void *args);
};
struct toast_handler {
    const struct handler_vt *v;
    volatile LONG refs;
    bool failed;
    char *id, *thread;
};

static HRESULT STDMETHODCALLTYPE h_qi(toast_handler *h, REFIID iid, void **out) {
    if (!out) return E_POINTER;
    const IID *mine = h->failed ? &IID_on_failed : &IID_on_activated;
    if (IsEqualIID(iid, &IID_unknown) || IsEqualIID(iid, &IID_agile) || IsEqualIID(iid, mine)) {
        InterlockedIncrement(&h->refs);
        *out = h;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE h_addref(toast_handler *h) { return (ULONG)InterlockedIncrement(&h->refs); }
static ULONG STDMETHODCALLTYPE h_release(toast_handler *h) {
    LONG n = InterlockedDecrement(&h->refs);
    if (n == 0) {
        free(h->id);
        free(h->thread);
        free(h);
    }
    return (ULONG)n;
}
static HRESULT STDMETHODCALLTYPE h_invoke(toast_handler *h, void *sender, void *args) {
    (void)sender;
    (void)args;
    if (h->failed) {
        InterlockedIncrement(&T.failures);
        InterlockedExchange(&T.failed_pending, 1);
        plat_sys_post(PLAT_EV_NOTIFY_AUTH_CHANGED);   /* 下一次界面线程取授权时重新读 Setting */
    } else {
        InterlockedIncrement(&T.activations);
        plat_notify_post_click(h->id, h->thread);
    }
    return S_OK;
}
static const struct handler_vt g_handler_vt = { h_qi, h_addref, h_release, h_invoke };

static char *dup0(const char *s) {
    size_t n = s ? strlen(s) : 0;
    char *d = malloc(n + 1);
    if (d) { if (n) memcpy(d, s, n); d[n] = 0; }
    return d;
}

static toast_handler *new_handler(bool failed, const char *id, const char *thread) {
    toast_handler *h = calloc(1, sizeof *h);
    if (!h) return NULL;
    h->v = &g_handler_vt;
    h->refs = 1;
    h->failed = failed;
    h->id = dup0(id);
    h->thread = dup0(thread);
    if (!h->id || !h->thread) { h_release(h); return NULL; }
    return h;
}

/* ---------------- 授权 ---------------- */

static void read_setting(void) {
    int s = -1;
    T.setting_reads++;
    if (T.notifier) {
        HRESULT hr = T.notifier->v->get_Setting(T.notifier, &s);
        note(hr);
        if (FAILED(hr)) s = -1;
    }
    T.setting = s;
    InterlockedExchange(&T.auth, plat_toast_auth_from_setting(s, plat__win_toast_registered()));
}

/* 放掉 Manager / 工厂 / Notifier（任一步失败时整体回滚，不留半初始化状态；复核 T052 中危） */
static void close_notifier(void) {
    if (T.notifier) T.notifier->v->Release(T.notifier);
    if (T.factory) T.factory->v->Release(T.factory);
    if (T.mgr) T.mgr->v->Release(T.mgr);
    T.notifier = NULL;
    T.factory = NULL;
    T.mgr = NULL;
}

/* 三个对象要么全有、要么全无：只有全有时才算打开（build_toast 解引用 T.factory，sys_remove_all 用 T.mgr）。 */
static bool open_notifier(void) {
    if (T.notifier && T.factory && T.mgr) return true;
    close_notifier();
    if (!load()) return false;
    ensure_com();
    HRESULT hr = E_FAIL;
    hstr cls = mkstr(L"Windows.UI.Notifications.ToastNotificationManager");
    if (cls && T.test_fail_step != 1) hr = T.get_factory(cls, &IID_mgr, (void **)&T.mgr);
    freestr(cls);
    note(hr);
    if (FAILED(hr)) T.mgr = NULL;
    if (T.mgr) {
        hr = E_FAIL;
        cls = mkstr(L"Windows.UI.Notifications.ToastNotification");
        if (cls && T.test_fail_step != 2) hr = T.get_factory(cls, &IID_factory, (void **)&T.factory);
        freestr(cls);
        note(hr);
        if (FAILED(hr)) T.factory = NULL;
    }
    if (T.factory) {
        hr = E_FAIL;
        hstr id = mkstr8(plat__win_toast_aumid());
        if (id && T.test_fail_step != 3) hr = T.mgr->v->CreateToastNotifierWithId(T.mgr, id, &T.notifier);
        freestr(id);
        note(hr);
        if (FAILED(hr)) T.notifier = NULL;
    }
    if (T.mgr && T.factory && T.notifier) return true;
    close_notifier();
    return false;
}

static int sys_auth(void *user) {
    (void)user;
    if (InterlockedExchange(&T.failed_pending, 0)) read_setting();
    return (int)InterlockedCompareExchange(&T.auth, 0, 0);
}

static void sys_refresh(void *user) {
    (void)user;
    InterlockedExchange(&T.failed_pending, 0);
    if (!T.notifier) open_notifier();
    read_setting();
    plat_sys_post(PLAT_EV_NOTIFY_AUTH_CHANGED);
}

static void sys_request(void *user) {
    if (!plat__win_toast_registered()) plat__win_toast_register();
    sys_refresh(user);
}

/* ---------------- 投递与保活 ---------------- */

static void drop_kept(kept_toast *k) {
    if (k->toast) {
        if (k->on_act) k->toast->v->remove_Activated(k->toast, k->t_act);
        if (k->on_fail) k->toast->v->remove_Failed(k->toast, k->t_fail);
        k->toast->v->Release(k->toast);
    }
    if (k->on_act) h_release(k->on_act);
    if (k->on_fail) h_release(k->on_fail);
    memset(k, 0, sizeof *k);
}

static void keep(const kept_toast *k) {
    /* 同 Tag（同一条消息再发）先放掉旧的；满了丢最旧的 */
    for (int i = 0; i < T.kept_n; i++) {
        if (strcmp(T.kept[i].tag, k->tag) == 0) {
            drop_kept(&T.kept[i]);
            memmove(&T.kept[i], &T.kept[i + 1], sizeof T.kept[0] * (size_t)(T.kept_n - i - 1));
            T.kept_n--;
            break;
        }
    }
    if (T.kept_n == KEEP_MAX) {
        drop_kept(&T.kept[0]);
        memmove(&T.kept[0], &T.kept[1], sizeof T.kept[0] * (KEEP_MAX - 1));
        T.kept_n--;
    }
    T.kept[T.kept_n++] = *k;
}

static rt_obj *make_xml(const plat_notification *n) {
    size_t cap = 512 + 6 * (strlen(n->title) + (n->body ? strlen(n->body) : 0));
    char *xml = malloc(cap);
    if (!xml) return NULL;
    rt_obj *doc = NULL;
    if (plat_toast_xml(n, xml, cap) > 0) {
        hstr cls = mkstr(L"Windows.Data.Xml.Dom.XmlDocument");
        rt_obj *inst = NULL;
        HRESULT hr = cls ? T.activate(cls, (void **)&inst) : E_FAIL;
        freestr(cls);
        note(hr);
        xml_io *io = NULL;
        if (SUCCEEDED(hr) && SUCCEEDED(hr = inst->v->QueryInterface(inst, &IID_xml_io, (void **)&io))) {
            hstr text = mkstr8(xml);
            hr = text ? io->v->LoadXml(io, text) : E_OUTOFMEMORY;
            freestr(text);
            note(hr);
            if (SUCCEEDED(hr)) hr = inst->v->QueryInterface(inst, &IID_xml_doc, (void **)&doc);
            if (FAILED(hr)) doc = NULL;
            io->v->Release(io);
        }
        if (inst) inst->v->Release(inst);
    }
    free(xml);
    return doc;
}

/* 建好 Toast 对象（XML、Tag / Group、Activated / Failed 委托），不 Show */
static bool build_toast(const plat_notification *n, kept_toast *out) {
    memset(out, 0, sizeof *out);   /* 失败时调用方 drop_kept 只释放已建好的部分 */
    if (!open_notifier()) return false;
    rt_obj *doc = make_xml(n);
    if (!doc) return false;
    kept_toast k;
    memset(&k, 0, sizeof k);
    HRESULT hr = T.factory->v->CreateToastNotification(T.factory, doc, &k.toast);
    doc->v->Release(doc);
    note(hr);
    if (FAILED(hr)) return false;
    plat_toast_tag(n->id, k.tag);
    tn_toast2 *t2 = NULL;
    if (SUCCEEDED(k.toast->v->QueryInterface(k.toast, &IID_toast2, (void **)&t2))) {
        char group[17];
        plat_toast_tag(n->thread ? n->thread : "", group);
        hstr tag = mkstr8(k.tag), grp = mkstr8(group);
        if (tag) t2->v->put_Tag(t2, tag);
        if (grp) t2->v->put_Group(t2, grp);
        freestr(tag);
        freestr(grp);
        t2->v->Release(t2);
    }
    k.on_act = new_handler(false, n->id, n->thread);
    k.on_fail = new_handler(true, n->id, n->thread);
    if (k.on_act && FAILED(k.toast->v->add_Activated(k.toast, k.on_act, &k.t_act))) { h_release(k.on_act); k.on_act = NULL; }
    if (k.on_fail && FAILED(k.toast->v->add_Failed(k.toast, k.on_fail, &k.t_fail))) { h_release(k.on_fail); k.on_fail = NULL; }
    *out = k;
    return k.on_act != NULL && k.on_fail != NULL;
}

static bool sys_post(const plat_notification *n, void *user) {
    (void)user;
    kept_toast k;
    if (!build_toast(n, &k)) {
        drop_kept(&k);
        return false;
    }
    HRESULT hr = T.notifier->v->Show(T.notifier, k.toast);
    note(hr);
    if (FAILED(hr)) {
        drop_kept(&k);
        InterlockedExchange(&T.failed_pending, 1);   /* 系统拒收：下次取授权时重读 Setting */
        return false;
    }
    keep(&k);
    return true;
}

static void sys_remove_all(void *user) {
    (void)user;
    if (!open_notifier()) return;
    tn_mgr2 *m2 = NULL;
    if (SUCCEEDED(T.mgr->v->QueryInterface(T.mgr, &IID_mgr2, (void **)&m2))) {
        tn_history *h = NULL;
        HRESULT hr = m2->v->get_History(m2, &h);
        note(hr);
        if (SUCCEEDED(hr) && h) {
            hstr id = mkstr8(plat__win_toast_aumid());
            if (id) note(h->v->ClearWithId(h, id));
            freestr(id);
            h->v->Release(h);
        }
        m2->v->Release(m2);
    }
    while (T.kept_n > 0) drop_kept(&T.kept[--T.kept_n]);
}

const plat_notify_backend *plat__win_toast_backend(void) {
    static const plat_notify_backend b = { sys_auth, sys_refresh, sys_request, sys_post, sys_remove_all, NULL };
    if (open_notifier()) read_setting();
    else InterlockedExchange(&T.auth, PLAT_NOTIFY_AUTH_UNAVAILABLE);
    return &b;
}

void plat__win_toast_prelaunch(void) {
    HMODULE shell = GetModuleHandleW(L"shell32.dll");
    set_aumid_fn f = shell ? (set_aumid_fn)(void *)GetProcAddress(shell, "SetCurrentProcessExplicitAppUserModelID") : NULL;
    wchar_t w[128];
    if (f && widen_to(plat__win_toast_aumid(), w, 128)) note(f(w));
}

void plat__win_toast_stop(void) {
    while (T.kept_n > 0) drop_kept(&T.kept[--T.kept_n]);
    close_notifier();
    if (T.com_owned) {   /* 与 ensure_com 配对（同一界面线程） */
        CoUninitialize();
        T.com_owned = false;
    }
}

/* ---------------- AUMID 登记（HKCU，无需管理员） ---------------- */

static bool key_path(wchar_t *out, int cap) {
    wchar_t id[128];
    if (!widen_to(plat__win_toast_aumid(), id, 128)) return false;
    return _snwprintf(out, (size_t)cap, L"Software\\Classes\\AppUserModelId\\%ls", id) > 0;
}

bool plat__win_toast_registered(void) {
    wchar_t path[256];
    HKEY k;
    if (!key_path(path, 256)) return false;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, path, 0, KEY_READ, &k) != ERROR_SUCCESS) return false;
    RegCloseKey(k);
    return true;
}

bool plat__win_toast_register(void) {
    wchar_t path[256];
    HKEY k;
    if (!key_path(path, 256)) return false;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, path, 0, NULL, 0, KEY_WRITE, NULL, &k, NULL) != ERROR_SUCCESS) return false;
    wchar_t name[64];   /* 按编译版本的显示名（T060） */
    if (!widen_to(plat_app_display_name(), name, 64)) wcscpy(name, L"Chatly");
    bool ok = RegSetValueExW(k, L"DisplayName", 0, REG_SZ, (const BYTE *)name, (DWORD)((wcslen(name) + 1) * sizeof(wchar_t))) ==
              ERROR_SUCCESS;
    char dir[1024], icon[1100];
    chatly_assets_dir(dir, sizeof dir);
    snprintf(icon, sizeof icon, "%s\\app_icon.ico", dir);
    wchar_t wicon[1100], full[1100];
    if (widen_to(icon, wicon, 1100) && GetFullPathNameW(wicon, 1100, full, NULL) > 0 &&
        GetFileAttributesW(full) != INVALID_FILE_ATTRIBUTES)
        RegSetValueExW(k, L"IconUri", 0, REG_SZ, (const BYTE *)full, (DWORD)((wcslen(full) + 1) * sizeof(wchar_t)));
    RegCloseKey(k);
    return ok;
}

bool plat__win_toast_unregister(void) {
    wchar_t path[256];
    if (!key_path(path, 256)) return false;
    LSTATUS r = RegDeleteKeyW(HKEY_CURRENT_USER, path);
    return r == ERROR_SUCCESS || r == ERROR_FILE_NOT_FOUND;
}

/* ---------------- 测试辅助 ---------------- */

long plat__win_toast_last_hr(void) { return InterlockedCompareExchange(&T.last_hr, 0, 0); }
int plat__win_toast_setting(void) { return T.setting; }
int plat__win_toast_alive(void) { return T.kept_n; }

bool plat__win_toast_test_build(const plat_notification *n) {
    kept_toast k;
    if (!build_toast(n, &k)) {
        drop_kept(&k);
        return false;
    }
    keep(&k);
    return true;
}

bool plat__win_toast_test_fail(int i) {
    if (i < 0 || i >= T.kept_n || !T.kept[i].on_fail) return false;
    toast_handler *h = T.kept[i].on_fail;
    return SUCCEEDED(h->v->Invoke(h, T.kept[i].toast, NULL));
}

long plat__win_toast_setting_reads(void) { return T.setting_reads; }

bool plat__win_toast_test_opened(void) { return T.notifier != NULL && T.factory != NULL; }

void plat__win_toast_test_fail_step(int step) { T.test_fail_step = step; }
bool plat__win_toast_test_partial(void) {
    int n = (T.mgr != NULL) + (T.factory != NULL) + (T.notifier != NULL);
    return n != 0 && n != 3;
}
bool plat__win_toast_test_any_open(void) { return T.mgr || T.factory || T.notifier; }
bool plat__win_toast_test_com_owned(void) { return T.com_owned; }

void plat__win_toast_test_clear_kept(void) {
    while (T.kept_n > 0) drop_kept(&T.kept[--T.kept_n]);
}

bool plat__win_toast_test_activate(int i) {
    if (i < 0 || i >= T.kept_n || !T.kept[i].on_act) return false;
    toast_handler *h = T.kept[i].on_act;
    return SUCCEEDED(h->v->Invoke(h, T.kept[i].toast, NULL));
}
