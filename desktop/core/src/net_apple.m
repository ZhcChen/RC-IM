/* 网络层 macOS 后端：NSURLSession（HTTP）与 NSURLSessionWebSocketTask（WebSocket）。用 ARC 编译（-fobjc-arc）。
 *
 * 每个 cc_net 一个短暂会话（ephemeral：不存 cookie、不用缓存）；会话委托在串行队列上收事件，按任务 ID 找到对应的 CCTask。
 * 核心线程同步等待：HTTP 等完成或截止时间；WebSocket 打开后持续挂一个 receive，消息放进 netq，核心线程从 netq 取。
 * cc_net_abort_all 让会话 invalidateAndCancel：全部任务以“已取消”结束，等待中的调用随之返回 CC_ERR_ABORTED。 */
#import <Foundation/Foundation.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chatly_core.h"
#include "net.h"
#include "netq.h"
#include "utf8.h"

/* ---------------------------------------------------------------- 任务上下文 */

@interface CCTask : NSObject {
@public
    netq *q; /* 仅 WebSocket；在 dealloc 里释放，回调持有本对象即可安全访问 */
    /* 传输（T072）：以下字段由 @synchronized(self) 保护。req 只在 cc_net_http 返回前有效，返回时清为 NULL，
     * 之后迟到的回调不再碰它与文件 */
    const cc_net_req *req;
    cc_net_sink sink;
    bool sinking;
    int sinkErr;
    char sinkMsg[128];
    uint64_t sent, sendTotal, recv, recvTotal;
}
@property(nonatomic, strong) NSCondition *cond;
@property(nonatomic, strong) NSMutableData *body;
@property(nonatomic, assign) size_t maxBody;
@property(nonatomic, assign) BOOL tooBig;
@property(nonatomic, assign) BOOL done;
@property(nonatomic, assign) BOOL opened;
@property(atomic, assign) BOOL closing; /* 我方已发起关闭（核心线程与回调队列都读写） */
@property(nonatomic, strong) NSError *error;
@property(nonatomic, strong) NSHTTPURLResponse *response;
@end

@implementation CCTask
- (instancetype)init {
    if ((self = [super init])) _cond = [[NSCondition alloc] init];
    return self;
}
- (void)dealloc {
    if (q) {
        netq_destroy(q);
        free(q);
    }
}
- (void)finish {
    [_cond lock];
    _done = YES;
    [_cond broadcast];
    [_cond unlock];
}
@end

static int map_error(NSError *e);

const char *cc_net_backend(void) { return "NSURLSession"; }

/* 报告对方关闭帧。NSURLSession 不认识的关闭码（如 1012–1014，枚举里没有）会被报成 1005，
 * 并把整个关闭帧负载（2 字节码 + 原因）放进 reason（2026-12-06 实测）。这里还原：
 * 报 1005 且 reason 至少 2 字节时，前 2 字节是线上的码，其余是原因（线上真没有码时负载为空，reason 也为空）。 */
static void report_peer_close(CCTask *c, NSInteger code, NSData *reason) {
    if (!c || !c->q) return;
    const uint8_t *r = reason.bytes;
    size_t n = reason.length;
    if (code == 1005 && n >= 2) {
        code = (NSInteger)(r[0] << 8 | r[1]);
        r += 2;
        n -= 2;
    }
    netq_peer_close(c->q, (uint16_t)code, r, n);
}

/* ---------------------------------------------------------------- 会话委托 */

@interface CCNetDelegate : NSObject <NSURLSessionDataDelegate, NSURLSessionWebSocketDelegate>
/* 键为任务对象地址：切换代理后新旧会话共用这个代理对象，taskIdentifier 只在单个会话内唯一 */
@property(nonatomic, strong) NSMutableDictionary<NSValue *, CCTask *> *tasks;
- (void)add:(CCTask *)ctx forTask:(NSURLSessionTask *)task;
- (void)remove:(NSURLSessionTask *)task;
@end

@implementation CCNetDelegate
- (instancetype)init {
    if ((self = [super init])) _tasks = [NSMutableDictionary dictionary];
    return self;
}
- (CCTask *)ctxFor:(NSURLSessionTask *)task {
    @synchronized(self) {
        return _tasks[[NSValue valueWithNonretainedObject:task]];
    }
}
- (void)add:(CCTask *)ctx forTask:(NSURLSessionTask *)task {
    @synchronized(self) {
        _tasks[[NSValue valueWithNonretainedObject:task]] = ctx;
    }
}
- (void)remove:(NSURLSessionTask *)task {
    @synchronized(self) {
        [_tasks removeObjectForKey:[NSValue valueWithNonretainedObject:task]];
    }
}

- (void)URLSession:(NSURLSession *)s dataTask:(NSURLSessionDataTask *)t didReceiveResponse:(NSURLResponse *)r
    completionHandler:(void (^)(NSURLSessionResponseDisposition))done {
    CCTask *c = [self ctxFor:t];
    NSHTTPURLResponse *h = [r isKindOfClass:[NSHTTPURLResponse class]] ? (NSHTTPURLResponse *)r : nil;
    if (h) c.response = h;
    BOOL ok = YES;
    if (c && h) {
        @synchronized(c) {
            const cc_net_req *q = c->req;
            if (q && q->out_path && (h.statusCode == 200 || h.statusCode == 206)) { /* 其他 2xx 不碰文件 */
                NSString *cr = [h valueForHTTPHeaderField:@"Content-Range"];
                NSString *cl = [h valueForHTTPHeaderField:@"Content-Length"];
                int rc = cc_net_sink_begin(&c->sink, q, (long)h.statusCode, cr.UTF8String, cl.UTF8String, c->sinkMsg,
                                           sizeof c->sinkMsg);
                if (rc != 0) {
                    c->sinkErr = rc;
                    ok = NO;
                } else {
                    c->sinking = true;
                    c->recv = c->sink.off;
                    c->recvTotal = c->sink.total;
                }
            } else if (h.expectedContentLength > 0) {
                c->recvTotal = (uint64_t)h.expectedContentLength;
            }
        }
    }
    done(ok ? NSURLSessionResponseAllow : NSURLSessionResponseCancel);
}

static void report_progress(CCTask *c) {
    const cc_net_req *q = c->req;
    if (q && q->progress) q->progress(q->progress_ctx, c->sent, c->sendTotal, c->recv, c->recvTotal);
}

- (void)URLSession:(NSURLSession *)s dataTask:(NSURLSessionDataTask *)t didReceiveData:(NSData *)data {
    CCTask *c = [self ctxFor:t];
    if (!c || c.tooBig) return;
    @synchronized(c) {
        if (c->sinking) {
            if (!c->req || c->sinkErr) return;
            __block int rc = 0;
            [data enumerateByteRangesUsingBlock:^(const void *bytes, NSRange range, BOOL *stop) {
                rc = cc_net_sink_write(&c->sink, bytes, range.length, c->sinkMsg, sizeof c->sinkMsg);
                if (rc != 0) *stop = YES;
            }];
            if (rc != 0) {
                c->sinkErr = rc;
                [t cancel];
                return;
            }
            c->recv = c->sink.off;
            report_progress(c);
            return;
        }
    }
    if (c.body.length + data.length > c.maxBody) {
        c.tooBig = YES;
        [t cancel];
        return;
    }
    [c.body appendData:data];
    @synchronized(c) {
        c->recv = c.body.length;
        report_progress(c);
    }
}

- (void)URLSession:(NSURLSession *)s task:(NSURLSessionTask *)t didSendBodyData:(int64_t)sent
    totalBytesSent:(int64_t)total totalBytesExpectedToSend:(int64_t)expected {
    (void)sent;
    CCTask *c = [self ctxFor:t];
    if (!c) return;
    @synchronized(c) {
        c->sent = total > 0 ? (uint64_t)total : 0;
        if (expected > 0) c->sendTotal = (uint64_t)expected;
        report_progress(c);
    }
}

/* 不跟随重定向：把 3xx 原样交给调用方（与之前的 curl 默认行为一致，API 不使用重定向） */
- (void)URLSession:(NSURLSession *)s task:(NSURLSessionTask *)t willPerformHTTPRedirection:(NSHTTPURLResponse *)r
        newRequest:(NSURLRequest *)req completionHandler:(void (^)(NSURLRequest *))done {
    done(nil);
}

- (void)URLSession:(NSURLSession *)s webSocketTask:(NSURLSessionWebSocketTask *)t didOpenWithProtocol:(NSString *)p {
    CCTask *c = [self ctxFor:t];
    if (!c) return;
    [c.cond lock];
    c.opened = YES;
    [c.cond broadcast];
    [c.cond unlock];
}

/* 关闭完成。对方先发关闭帧时这是对方的码；我方先发起时 NSURLSession 立刻报告我方自己的码
 * （不等对方回应，2026-12-06 实测），不能当作对方的关闭帧，只标记连接结束。 */
- (void)URLSession:(NSURLSession *)s webSocketTask:(NSURLSessionWebSocketTask *)t
    didCloseWithCode:(NSURLSessionWebSocketCloseCode)code reason:(NSData *)reason {
    CCTask *c = [self ctxFor:t];
    if (!c) return;
    if (c.closing) {
        if (c->q) netq_fail(c->q, CC_ERR_CLOSED);
    } else {
        report_peer_close(c, code, reason);
    }
}

- (void)URLSession:(NSURLSession *)s task:(NSURLSessionTask *)t didCompleteWithError:(NSError *)error {
    CCTask *c = [self ctxFor:t];
    if (!c) return;
    if ([t.response isKindOfClass:[NSHTTPURLResponse class]] && !c.response) c.response = (NSHTTPURLResponse *)t.response;
    c.error = error;
    if (c->q) netq_fail(c->q, error ? map_error(error) : CC_ERR_CLOSED);
    [self remove:t];
    [c finish];
}
@end

/* ---------------------------------------------------------------- 句柄 */

struct cc_net {
    void *session;  /* NSURLSession（__bridge_retained），新任务都建在它上面 */
    void *delegate; /* CCNetDelegate（会话也强引用它，直到失效）；切换代理后新旧会话共用 */
    void *queue;    /* NSOperationQueue（__bridge_retained），串行；新旧会话共用，回调不会并行 */
    void *retired;  /* NSMutableArray<NSURLSession *>：切换代理前的旧会话，任务跑完后自行失效；放弃时一并取消 */
    char *ua;
    cc_mutex mu;    /* 保护 session、retired、aborted 与“检查后建任务”，避免在已失效的会话上建任务 */
    bool aborted;
};

struct cc_net_ws {
    cc_net *net;
    void *task; /* NSURLSessionWebSocketTask（__bridge_retained） */
    void *ctx;  /* CCTask（__bridge_retained） */
};

static void set_err(char *err, size_t cap, const char *msg) {
    if (err && cap) snprintf(err, cap, "%s", msg);
}

static void describe(NSError *e, char *out, size_t cap) {
    if (!out || !cap) return;
    snprintf(out, cap, "%s（%s %ld）", e.localizedDescription.UTF8String ?: "网络错误", e.domain.UTF8String ?: "?",
             (long)e.code);
}

static int map_error(NSError *e) {
    if (!e) return 0;
    if ([e.domain isEqualToString:NSURLErrorDomain]) {
        switch (e.code) {
        case NSURLErrorCancelled: return CC_ERR_ABORTED;
        case NSURLErrorTimedOut: return CC_ERR_TIMEOUT;
        case NSURLErrorBadURL:
        case NSURLErrorUnsupportedURL: return CC_ERR_INVALID;
        case NSURLErrorDataLengthExceedsMaximum: return CC_ERR_TOO_BIG;
        case NSURLErrorBadServerResponse:
        case NSURLErrorCannotParseResponse: return CC_ERR_PROTOCOL;
        case NSURLErrorSecureConnectionFailed:
        case NSURLErrorServerCertificateHasBadDate:
        case NSURLErrorServerCertificateUntrusted:
        case NSURLErrorServerCertificateHasUnknownRoot:
        case NSURLErrorServerCertificateNotYetValid:
        case NSURLErrorClientCertificateRejected:
        case NSURLErrorClientCertificateRequired: return CC_ERR_TLS;
        default: return CC_ERR_NETWORK;
        }
    }
    if ([e.domain isEqualToString:NSPOSIXErrorDomain]) {
        if (e.code == EMSGSIZE) return CC_ERR_TOO_BIG;
        if (e.code == ETIMEDOUT) return CC_ERR_TIMEOUT;
        if (e.code == ECANCELED) return CC_ERR_ABORTED;
        if (e.code == EPROTO) return CC_ERR_PROTOCOL; /* 对方帧违反协议（实测：非法 UTF-8、带掩码、孤立续帧） */
    }
    return CC_ERR_NETWORK;
}

static NSURLSession *session_of(cc_net *n) { return (__bridge NSURLSession *)n->session; }
static CCNetDelegate *delegate_of(cc_net *n) { return (__bridge CCNetDelegate *)n->delegate; }

static NSURLSessionConfiguration *make_conf(const char *ua, cc_proxy_mode mode, const char *host, int port) {
    NSURLSessionConfiguration *conf = [NSURLSessionConfiguration ephemeralSessionConfiguration];
    conf.HTTPCookieStorage = nil;
    conf.HTTPShouldSetCookies = NO;
    conf.URLCache = nil;
    conf.requestCachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
    conf.timeoutIntervalForResource = 7 * 24 * 3600; /* WebSocket 长连接不受资源总时长限制；HTTP 由我方截止时间控制 */
    if (ua && *ua) conf.HTTPAdditionalHeaders = @{ @"User-Agent" : @(ua) };
    if (mode == CC_PROXY_MANUAL && host && *host && port > 0 && port < 65536) {
        NSString *h = @(host);
        /* 偏好里 IPv6 写作 [addr]（Windows 拼 host:port 需要）；CFNetwork 的代理主机键要不带方括号的地址 */
        if (h.length > 2 && [h hasPrefix:@"["] && [h hasSuffix:@"]"]) h = [h substringWithRange:NSMakeRange(1, h.length - 2)];
        NSNumber *p = @(port);
        /* HTTPS 键的常量只在 macOS 头文件里，直接写其取值 */
        conf.connectionProxyDictionary = @{
            (NSString *)kCFNetworkProxiesHTTPEnable : @1,
            (NSString *)kCFNetworkProxiesHTTPProxy : h,
            (NSString *)kCFNetworkProxiesHTTPPort : p,
            @"HTTPSEnable" : @1,
            @"HTTPSProxy" : h,
            @"HTTPSPort" : p,
        };
    } else if (mode == CC_PROXY_MANUAL || mode == CC_PROXY_DIRECT) {
        conf.connectionProxyDictionary = @{}; /* 空字典 = 不用代理（nil 才是跟随系统） */
    }
    return conf;
}

cc_net *cc_net_create(const cc_net_config *cfg, char *err, size_t errcap) {
    cc_net *n = calloc(1, sizeof *n);
    const char *ua = cfg && cfg->user_agent ? cfg->user_agent : "";
    if (n) n->ua = malloc(strlen(ua) + 1);
    if (!n || !n->ua) {
        free(n);
        set_err(err, errcap, "内存不足");
        return NULL;
    }
    strcpy(n->ua, ua);
    @autoreleasepool {
        NSURLSessionConfiguration *conf = make_conf(n->ua, cfg ? cfg->proxy_mode : CC_PROXY_AUTO,
                                                    cfg ? cfg->proxy_host : NULL, cfg ? cfg->proxy_port : 0);
        NSOperationQueue *queue = [[NSOperationQueue alloc] init];
        queue.maxConcurrentOperationCount = 1;
        queue.name = @"chatly.net";
        CCNetDelegate *d = [[CCNetDelegate alloc] init];
        NSURLSession *s = [NSURLSession sessionWithConfiguration:conf delegate:d delegateQueue:queue];
        if (!s) {
            free(n->ua);
            free(n);
            set_err(err, errcap, "无法创建网络会话");
            return NULL;
        }
        n->session = (__bridge_retained void *)s;
        n->delegate = (__bridge_retained void *)d;
        n->queue = (__bridge_retained void *)queue;
        n->retired = (__bridge_retained void *)[NSMutableArray array];
    }
    cc_mutex_init(&n->mu);
    return n;
}

int cc_net_set_proxy(cc_net *n, cc_proxy_mode mode, const char *host, int port, char *err, size_t errcap) {
    if (!n) return CC_ERR_INVALID;
    int rc = 0;
    @autoreleasepool {
        NSURLSessionConfiguration *conf = make_conf(n->ua, mode, host, port);
        cc_mutex_lock(&n->mu);
        if (n->aborted) {
            rc = CC_ERR_ABORTED;
            set_err(err, errcap, "已放弃");
        } else {
            NSURLSession *s = [NSURLSession sessionWithConfiguration:conf delegate:delegate_of(n)
                                                       delegateQueue:(__bridge NSOperationQueue *)n->queue];
            if (!s) {
                rc = CC_ERR_NETWORK;
                set_err(err, errcap, "无法创建网络会话");
            } else {
                NSURLSession *old = (__bridge_transfer NSURLSession *)n->session;
                n->session = (__bridge_retained void *)s;
                /* 旧会话上进行中的请求与 WebSocket 照常跑完，之后会话自行失效；放弃时由 abort_all 一并取消 */
                [old finishTasksAndInvalidate];
                [(__bridge NSMutableArray *)n->retired addObject:old];
            }
        }
        cc_mutex_unlock(&n->mu);
    }
    return rc;
}

/* 取消旧会话上仍在进行的任务。旧会话已 finishTasksAndInvalidate，之后再 invalidateAndCancel 不会取消
 * 进行中的任务（2026-12-06 实测：WebSocket 一直不断），所以逐个 cancel。调用方持有 n->mu。
 * 取消是异步的（任务列表在回调队列上取到）：abort_all 返回时旧会话上的操作可能还要片刻才结束。
 * 已退役的会话留到 destroy 才释放（切换代理是用户操作，次数有限）。 */
static void cancel_retired(cc_net *n) {
    for (NSURLSession *old in (__bridge NSMutableArray *)n->retired) {
        [old getAllTasksWithCompletionHandler:^(NSArray<__kindof NSURLSessionTask *> *tasks) {
            for (NSURLSessionTask *t in tasks) [t cancel];
        }];
    }
}

void cc_net_abort_all(cc_net *n) {
    if (!n) return;
    cc_mutex_lock(&n->mu);
    if (!n->aborted) {
        n->aborted = true;
        @autoreleasepool {
            [session_of(n) invalidateAndCancel];
            cancel_retired(n);
        }
    }
    cc_mutex_unlock(&n->mu);
}

void cc_net_destroy(cc_net *n) {
    if (!n) return;
    @autoreleasepool {
        cc_mutex_lock(&n->mu);
        if (!n->aborted) {
            [session_of(n) invalidateAndCancel];
            cancel_retired(n);
        }
        n->aborted = true;
        cc_mutex_unlock(&n->mu);
        NSURLSession *s = (__bridge_transfer NSURLSession *)n->session;
        CCNetDelegate *d = (__bridge_transfer CCNetDelegate *)n->delegate;
        NSOperationQueue *q = (__bridge_transfer NSOperationQueue *)n->queue;
        NSMutableArray *r = (__bridge_transfer NSMutableArray *)n->retired;
        (void)s;
        (void)d;
        (void)q;
        (void)r;
    }
    cc_mutex_destroy(&n->mu);
    free(n->ua);
    free(n);
}

static bool is_aborted(cc_net *n) {
    cc_mutex_lock(&n->mu);
    bool a = n->aborted;
    cc_mutex_unlock(&n->mu);
    return a;
}

/* 在未失效的会话上建任务、登记并启动；已放弃返回 nil。
 * 建任务也必须在锁内：在已 invalidate 的会话上建任务会抛 NSGenericException（2026-12-06 实测） */
static NSURLSessionTask *start_task(cc_net *n, CCTask *ctx, NSURLSessionTask * (^make)(NSURLSession *s)) {
    NSURLSessionTask *task = nil;
    cc_mutex_lock(&n->mu);
    if (!n->aborted) {
        task = make(session_of(n));
        if (task) {
            [delegate_of(n) add:ctx forTask:task];
            [task resume];
        }
    }
    cc_mutex_unlock(&n->mu);
    return task;
}

/* 把 "Name: value" 列表加到请求上；格式不对返回 false（规则见 cc_net_header_ok） */
static bool add_headers(NSMutableURLRequest *req, const char *const *headers) {
    for (const char *const *h = headers; h && *h; h++) {
        if (!cc_net_header_ok(*h)) return false;
        const char *colon = strchr(*h, ':');
        NSString *name = [[NSString alloc] initWithBytes:*h length:(NSUInteger)(colon - *h) encoding:NSUTF8StringEncoding];
        const char *v = colon + 1;
        while (*v == ' ' || *v == '\t') v++;
        NSString *value = @(v);
        if (!name || !value) return false;
        [req setValue:value forHTTPHeaderField:name];
    }
    return true;
}

static NSURL *parse_url(const char *url, bool ws) {
    if (!url || !*url) return nil;
    NSString *s = @(url);
    if (!s) return nil;
    NSURL *u = [NSURL URLWithString:s];
    if (!u || !u.host.length) return nil;
    NSString *scheme = u.scheme.lowercaseString;
    bool http = [scheme isEqualToString:@"http"] || [scheme isEqualToString:@"https"];
    bool wss = [scheme isEqualToString:@"ws"] || [scheme isEqualToString:@"wss"];
    if (!(http || (ws && wss))) return nil;
    return u;
}

/* 等任务完成、截止时间到（取消并记超时）或句柄放弃。返回 true 表示超时。 */
static bool wait_done(CCTask *ctx, NSURLSessionTask *task, uint64_t deadline, BOOL (^ready)(void)) {
    bool timed_out = false;
    [ctx.cond lock];
    while (!ready()) {
        uint64_t now = cc_now_ms();
        if (now >= deadline) {
            if (!timed_out) {
                timed_out = true;
                [ctx.cond unlock];
                [task cancel];
                [ctx.cond lock];
            }
            [ctx.cond waitUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
            continue;
        }
        uint64_t slice = deadline - now;
        [ctx.cond waitUntilDate:[NSDate dateWithTimeIntervalSinceNow:(double)slice / 1000.0]];
    }
    [ctx.cond unlock];
    return timed_out;
}

/* ---------------------------------------------------------------- HTTP */

static void cancel_task(void *ctx) { [(__bridge NSURLSessionTask *)ctx cancel]; }

/* 响应头拼成 "Name: value\r\n" 文本（malloc）；没有响应返回 NULL */
static char *head_text(NSHTTPURLResponse *r) {
    if (!r) return NULL;
    NSMutableString *s = [NSMutableString string];
    [r.allHeaderFields enumerateKeysAndObjectsUsingBlock:^(id k, id v, BOOL *stop) {
        (void)stop;
        [s appendFormat:@"%@: %@\r\n", k, v];
    }];
    const char *u = s.UTF8String;
    size_t n = u ? strlen(u) : 0;
    char *out = malloc(n + 1);
    if (out) {
        if (n) memcpy(out, u, n);
        out[n] = 0;
    }
    return out;
}

int cc_net_http(cc_net *n, const cc_net_req *req, cc_net_resp *resp) {
    memset(resp, 0, sizeof *resp);
    resp->body = calloc(1, 1);
    if (!resp->body) {
        set_err(resp->error, sizeof resp->error, "内存不足");
        return CC_ERR_NOMEM;
    }
    if (!n || !req) {
        set_err(resp->error, sizeof resp->error, "参数无效");
        return CC_ERR_INVALID;
    }
    uint64_t t0 = cc_now_ms();
    int rc = 0;
    @autoreleasepool {
        NSURL *url = parse_url(req->url, false);
        if (!url) {
            set_err(resp->error, sizeof resp->error, "地址无效（只支持 http/https）");
            return CC_ERR_INVALID;
        }
        /* 传输（stall_ms > 0）：系统的 timeoutInterval 就是“停顿多久算超时”；总时长 timeout_ms 为 0 时不限 */
        int timeout = req->timeout_ms > 0 ? req->timeout_ms : req->stall_ms > 0 ? 0 : 15000;
        NSMutableURLRequest *r = [NSMutableURLRequest requestWithURL:url];
        r.HTTPMethod = req->method ? @(req->method) : @"GET";
        r.timeoutInterval = (req->stall_ms > 0 ? req->stall_ms : timeout) / 1000.0;
        if (!add_headers(r, req->headers)) {
            set_err(resp->error, sizeof resp->error, "请求头格式无效");
            return CC_ERR_INVALID;
        }
        if (req->body && req->body_len) r.HTTPBody = [NSData dataWithBytes:req->body length:req->body_len];

        CCTask *ctx = [[CCTask alloc] init];
        ctx.body = [NSMutableData data];
        /* 写文件时 max_body 管文件总长，内存里只放非 2xx 的错误正文 */
        ctx.maxBody = req->max_body && !req->out_path ? req->max_body : (size_t)8 << 20;
        if (ctx.maxBody > CC_NET_MAX_LIMIT) ctx.maxBody = CC_NET_MAX_LIMIT;
        ctx->req = req;
        ctx->sendTotal = req->body ? req->body_len : 0;
        if (cc_net_cancel_fired(req->cancel)) {
            set_err(resp->error, sizeof resp->error, "已取消");
            return CC_ERR_ABORTED;
        }
        NSURLSessionTask *task = start_task(n, ctx, ^NSURLSessionTask *(NSURLSession *s) {
            return [s dataTaskWithRequest:r];
        });
        if (!task) {
            set_err(resp->error, sizeof resp->error, "已放弃");
            return CC_ERR_ABORTED;
        }
        /* 令牌持有 task 的强引用直到 unbind（CFBridgingRetain / Release） */
        void *held = (void *)CFBridgingRetain(task);
        if (!cc_net_cancel_bind(req->cancel, cancel_task, held)) [task cancel];
        bool timed_out = wait_done(ctx, task, timeout ? t0 + (uint64_t)timeout : UINT64_MAX, ^BOOL { return ctx.done; });
        cc_net_cancel_unbind(req->cancel);
        CFBridgingRelease(held);
        bool cancelled = cc_net_cancel_fired(req->cancel);
        int sink_err;
        @synchronized(ctx) { /* 迟到的回调从此不再碰 req 与文件 */
            ctx->req = NULL;
            sink_err = ctx->sinkErr;
            resp->file_size = ctx->sink.off;
            cc_net_sink_close(&ctx->sink);
            if (sink_err) snprintf(resp->error, sizeof resp->error, "%s", ctx->sinkMsg);
        }
        resp->head = head_text(ctx.response);
        resp->total_ms = (double)(cc_now_ms() - t0);
        if (sink_err && !cancelled) {
            rc = sink_err;
        } else if (cancelled && !ctx.tooBig) {
            rc = CC_ERR_ABORTED;
            set_err(resp->error, sizeof resp->error, "已取消");
        } else if (ctx.tooBig) {
            rc = CC_ERR_TOO_BIG;
            set_err(resp->error, sizeof resp->error, "响应体超过上限");
        } else if (timed_out) {
            rc = CC_ERR_TIMEOUT;
            set_err(resp->error, sizeof resp->error, "请求超时");
        } else if (ctx.error) {
            rc = is_aborted(n) ? CC_ERR_ABORTED : map_error(ctx.error);
            describe(ctx.error, resp->error, sizeof resp->error);
        } else {
            NSUInteger len = ctx.body.length;
            char *b = malloc(len + 1);
            if (!b) {
                set_err(resp->error, sizeof resp->error, "内存不足");
                return CC_ERR_NOMEM;
            }
            if (len) memcpy(b, ctx.body.bytes, len);
            b[len] = 0;
            free(resp->body);
            resp->body = b;
            resp->len = len;
            resp->status = ctx.response ? (long)ctx.response.statusCode : 0;
        }
        if (rc != 0) resp->file_size = 0;
    }
    return rc;
}

void cc_net_resp_free(cc_net_resp *resp) {
    if (!resp) return;
    free(resp->body);
    resp->body = NULL;
    free(resp->head);
    resp->head = NULL;
    resp->len = 0;
}

/* ---------------------------------------------------------------- WebSocket */

static void ws_receive(NSURLSessionWebSocketTask *t, CCTask *c);

static void ws_receive(NSURLSessionWebSocketTask *t, CCTask *c) {
    [t receiveMessageWithCompletionHandler:^(NSURLSessionWebSocketMessage *m, NSError *e) {
        if (e || !m) {
            /* 对方关闭帧由 didCloseWithCode 报告；这里兜底：对方已关闭（且不是我方发起）时按关闭处理，
             * 其他错误留给 didCompleteWithError（它最后到达，带最终错误） */
            if (!c.closing && t.closeCode != NSURLSessionWebSocketCloseCodeInvalid)
                report_peer_close(c, t.closeCode, t.closeReason);
            else if (e && !c.closing)
                netq_fail(c->q, map_error(e));
            return;
        }
        int rc;
        if (m.type == NSURLSessionWebSocketMessageTypeString) {
            NSString *s = m.string;
            const char *u = s.UTF8String;
            rc = netq_push(c->q, CC_NET_WS_TEXT, u ? u : "", u ? strlen(u) : 0);
        } else {
            rc = netq_push(c->q, CC_NET_WS_BINARY, m.data.bytes, m.data.length);
        }
        if (rc == CC_ERR_PROTOCOL) {
            c.closing = YES;
            [t cancelWithCloseCode:1007 reason:nil];
            netq_fail(c->q, CC_ERR_PROTOCOL);
            return;
        }
        if (rc != 0) {
            c.closing = YES;
            [t cancelWithCloseCode:1011 reason:nil];
            netq_fail(c->q, rc);
            return;
        }
        ws_receive(t, c);
    }];
}

int cc_net_ws_connect(cc_net *n, const char *url, const char *const *headers, int timeout_ms, size_t max_message,
                      cc_net_ws **out, int *http_status, char *err, size_t errcap) {
    *out = NULL;
    if (http_status) *http_status = 0;
    set_err(err, errcap, "");
    if (!n) {
        set_err(err, errcap, "参数无效");
        return CC_ERR_INVALID;
    }
    uint64_t t0 = cc_now_ms();
    int timeout = timeout_ms > 0 ? timeout_ms : 15000;
    cc_net_ws *ws = NULL;
    @autoreleasepool {
        NSURL *u = parse_url(url, true);
        if (!u) {
            set_err(err, errcap, "地址无效（只支持 ws/wss/http/https）");
            return CC_ERR_INVALID;
        }
        NSMutableURLRequest *r = [NSMutableURLRequest requestWithURL:u];
        r.timeoutInterval = timeout / 1000.0;
        if (!add_headers(r, headers)) {
            set_err(err, errcap, "请求头格式无效");
            return CC_ERR_INVALID;
        }
        ws = calloc(1, sizeof *ws);
        netq *q = calloc(1, sizeof *q);
        if (!ws || !q) {
            free(ws);
            free(q);
            set_err(err, errcap, "内存不足");
            return CC_ERR_NOMEM;
        }
        netq_init(q);
        CCTask *ctx = [[CCTask alloc] init];
        ctx->q = q;
        size_t lim = max_message ? max_message : (size_t)16 << 20;
        NSInteger max = (NSInteger)(lim > CC_NET_MAX_LIMIT ? CC_NET_MAX_LIMIT : lim);
        NSURLSessionWebSocketTask *task = (NSURLSessionWebSocketTask *)start_task(n, ctx, ^NSURLSessionTask *(NSURLSession *s) {
            NSURLSessionWebSocketTask *t = [s webSocketTaskWithRequest:r];
            t.maximumMessageSize = max;
            return t;
        });
        if (!task) {
            free(ws);
            set_err(err, errcap, "已放弃");
            return CC_ERR_ABORTED;
        }
        bool timed_out = wait_done(ctx, task, t0 + (uint64_t)timeout, ^BOOL { return ctx.opened || ctx.done; });
        if (!ctx.opened || ctx.done) {
            [task cancel];
            int status = ctx.response ? (int)ctx.response.statusCode : 0;
            if (!status && [task.response isKindOfClass:[NSHTTPURLResponse class]])
                status = (int)((NSHTTPURLResponse *)task.response).statusCode;
            if (http_status) *http_status = status;
            free(ws);
            if (timed_out) {
                set_err(err, errcap, "连接超时");
                return CC_ERR_TIMEOUT;
            }
            if (is_aborted(n)) {
                set_err(err, errcap, "已放弃");
                return CC_ERR_ABORTED;
            }
            if (status > 0) {
                if (err && errcap) snprintf(err, errcap, "WebSocket 握手被拒绝（HTTP %d）", status);
                return CC_ERR_HANDSHAKE;
            }
            if (ctx.error) describe(ctx.error, err, errcap);
            else set_err(err, errcap, "连接失败");
            return ctx.error ? map_error(ctx.error) : CC_ERR_NETWORK;
        }
        if (http_status) *http_status = 101;
        ws_receive(task, ctx);
        ws->net = n;
        ws->task = (__bridge_retained void *)task;
        ws->ctx = (__bridge_retained void *)ctx;
    }
    *out = ws;
    return 0;
}

static CCTask *ctx_of(cc_net_ws *ws) { return (__bridge CCTask *)ws->ctx; }
static NSURLSessionWebSocketTask *task_of(cc_net_ws *ws) { return (__bridge NSURLSessionWebSocketTask *)ws->task; }

int cc_net_ws_send(cc_net_ws *ws, bool binary, const void *data, size_t len) {
    if (!ws || (!data && len)) return CC_ERR_INVALID;
    if (!binary && !cc_utf8_valid((const uint8_t *)data, len)) return CC_ERR_INVALID;
    CCTask *c = ctx_of(ws);
    if (netq_ended(c->q) || c.closing) return CC_ERR_CLOSED;
    __block int rc = 0;
    @autoreleasepool {
        NSURLSessionWebSocketMessage *m;
        if (binary) {
            m = [[NSURLSessionWebSocketMessage alloc] initWithData:[NSData dataWithBytes:data length:len]];
        } else {
            NSString *s = [[NSString alloc] initWithBytes:data length:len encoding:NSUTF8StringEncoding];
            if (!s) return CC_ERR_INVALID;
            m = [[NSURLSessionWebSocketMessage alloc] initWithString:s];
        }
        dispatch_semaphore_t sem = dispatch_semaphore_create(0);
        [task_of(ws) sendMessage:m
               completionHandler:^(NSError *e) {
                   if (e) rc = map_error(e);
                   dispatch_semaphore_signal(sem);
               }];
        /* 发送卡住（对方不读、缓冲塞满）15 秒视为连接失效 */
        if (dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 15 * NSEC_PER_SEC)) != 0) {
            /* 先标记再取消：取消引发的回调不会被当成对方关闭 */
            c.closing = YES;
            netq_fail(c->q, CC_ERR_NETWORK);
            [task_of(ws) cancel];
            /* 取消后回调一定会到，等它结束再返回，避免回调写已出栈的 rc */
            dispatch_semaphore_wait(sem, DISPATCH_TIME_FOREVER);
            return CC_ERR_NETWORK;
        }
    }
    if (rc != 0) {
        /* 取消类错误也可能来自读回调的 1007/1011 关闭，只有真的 abort_all 过才报 ABORTED */
        rc = is_aborted(ws->net) ? CC_ERR_ABORTED : CC_ERR_NETWORK;
        netq_fail(c->q, rc);
        return rc;
    }
    return 0;
}

int cc_net_ws_recv(cc_net_ws *ws, int timeout_ms, cc_net_ws_msg *msg) {
    if (!ws || !msg) return CC_ERR_INVALID;
    return netq_recv(ctx_of(ws)->q, timeout_ms, msg);
}

int cc_net_ws_close(cc_net_ws *ws, uint16_t code, int wait_ms, uint16_t *peer_code) {
    if (!ws) return CC_ERR_INVALID;
    if (!netq_close_code_ok(code)) return CC_ERR_INVALID;
    CCTask *c = ctx_of(ws);
    if (!netq_ended(c->q) && !c.closing) {
        c.closing = YES;
        [task_of(ws) cancelWithCloseCode:(NSURLSessionWebSocketCloseCode)code reason:nil];
    }
    return netq_wait_closed(c->q, wait_ms, peer_code);
}

void cc_net_ws_free(cc_net_ws *ws) {
    if (!ws) return;
    @autoreleasepool {
        NSURLSessionWebSocketTask *t = (__bridge_transfer NSURLSessionWebSocketTask *)ws->task;
        CCTask *c = (__bridge_transfer CCTask *)ws->ctx;
        c.closing = YES;
        [t cancel];
        /* 回调仍持有 c（及其中的 netq），最后一个引用释放时 dealloc 回收 */
        (void)c;
    }
    free(ws);
}
