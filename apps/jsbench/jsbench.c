/*
 * ArgonOS - JSBENCH.AXE: what a modern JavaScript engine costs on this board.
 *
 * The question it answers comes before the browser: how fast QuickJS-ng
 * compiles and runs the scripts real sites ship, and how much memory that
 * takes.  The browser's design (how much JavaScript to run at all, and when)
 * follows from these numbers.
 *
 *   run jsbench.axe                 the built-in micro benchmark only
 *   run jsbench.axe a:\x.js ...     plus, for each file: compile, then run it
 *                                   against a stub window/document
 *
 * For each file it prints one line per phase:
 *   compile  <ms>  <KB/s>  live <KB>  peak <KB>
 *   run      <ms>  ok|exception: <message>
 *
 * The same file builds on the PC (tools/host build in build.py), so every
 * number has a desktop counterpart from the same engine and the same input.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quickjs.h"

#ifdef JSBENCH_HOST
#include <time.h>
static uint64_t now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}
#define out printf
#else
#include <stdarg.h>
#include <argon/argon.h>
/* The task's own stack only reads files and prints; the engine runs on its
 * own 256 KB stack in the arena (onstack.S).  5 MB of arena in all. */
AG_APP_SIZED("JSBENCH", "0.1", "argon", 0, 0, 5000 * 1024);
static uint64_t now_us(void) { return (uint64_t)ag_micros(); }

/* While the engine runs on its own stack, output is kept here and printed
 * on the way back: printing reaches the console driver, and nothing on that
 * stack may risk a flash operation. */
static char s_outbuf[16 * 1024];
static size_t s_outlen;
static int s_buffering;

static void out_flush(void)
{
    if (s_outlen) {
        s_outbuf[s_outlen] = 0;
        ag_print(s_outbuf);
        s_outlen = 0;
    }
}

static void out(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    if (s_buffering) {
        size_t room = sizeof s_outbuf - 1 - s_outlen;
        int n = vsnprintf(s_outbuf + s_outlen, room, fmt, ap);
        if (n > 0) {
            s_outlen += (size_t)n < room ? (size_t)n : room;
        }
    } else {
        char line[512];
        vsnprintf(line, sizeof line, fmt, ap);
        ag_print(line);
    }
    va_end(ap);
}
#endif

/* ---- the engine's heap -------------------------------------------------- */

/*
 * Everything the engine allocates, and the source buffers, come from one
 * region managed by jsheap (TLSF): no kernel call per allocation, and freed
 * parser state merges back into room for anything.  Its own counters are the
 * live total and the peak, headers included - what the arena really pays.
 */
#include "jsheap.h"

#define s_live jsheap_used()
#define s_peak jsheap_peak()
#define RESET_PEAK() jsheap_reset_peak()

static void *h_malloc(void *opaque, size_t n)
{
    (void)opaque;
    return jsheap_malloc(n);
}

static void *h_calloc(void *opaque, size_t count, size_t size)
{
    (void)opaque;
    size_t n = count * size;
    void *p = jsheap_malloc(n);
    if (p != NULL) {
        memset(p, 0, n);
    }
    return p;
}

static void h_free(void *opaque, void *p)
{
    (void)opaque;
    jsheap_free(p);
}

static void *h_realloc(void *opaque, void *p, size_t n)
{
    (void)opaque;
    return jsheap_realloc(p, n);
}

static size_t h_usable(const void *p) { return jsheap_usable(p); }

static const JSMallocFunctions k_mf = {
    h_calloc, h_malloc, h_free, h_realloc, h_usable,
};

/* ---- time budget --------------------------------------------------------- */

static uint64_t s_deadline;
static int s_dump;

static int interrupt(JSContext *rt, void *opaque)
{
    (void)rt;
    (void)opaque;
    return s_deadline != 0 && now_us() > s_deadline;
}

/* ---- console.log, so a script can say something -------------------------- */

static JSValue js_log(JSContext *ctx, JSValueConst this_val, int argc,
                      JSValueConst *argv)
{
    (void)this_val;
    for (int i = 0; i < argc; i++) {
        const char *s = JS_ToCString(ctx, argv[i]);
        if (s) {
            out("%s%s", i ? " " : "", s);
            JS_FreeCString(ctx, s);
        }
    }
    out("\n");
    return JS_UNDEFINED;
}

/*
 * A browser-shaped global, just enough that a bundle's top level runs instead
 * of dying on the first `window.`: every unknown property of document,
 * navigator, location and the elements they return is a callable that returns
 * another such object.  This measures the engine, not a DOM.
 */
static const char k_stub[] =
    "(function(g){\n"
    "  function mk(name){\n"
    "    var f = function(){ return mk(name+'()'); };\n"
    "    return new Proxy(f, {\n"
    "      get: function(t,k){\n"
    "        if (k === Symbol.toPrimitive) return function(){ return ''; };\n"
    "        if (k === 'length') return 0;\n"
    "        if (k === 'then') return undefined;\n"
    "        if (k in t) return t[k];\n"
    "        return t[k] = mk(name+'.'+String(k));\n"
    "      },\n"
    "      set: function(t,k,v){ t[k]=v; return true; },\n"
    "      has: function(){ return true; },\n"
    "      construct: function(){ return mk(name+'new'); }\n"
    "    });\n"
    "  }\n"
    "  g.window = g; g.self = g; g.top = g; g.parent = g;\n"
    "  g.document = mk('document'); g.navigator = { userAgent: 'Mozilla/5.0 "
    "ArgonOS', language: 'ru', languages: ['ru','en'], platform: 'ArgonOS' };\n"
    "  g.location = { href: 'https://example.com/', protocol: 'https:', host: "
    "'example.com', hostname: 'example.com', pathname: '/', search: '', hash: "
    "'', origin: 'https://example.com' };\n"
    "  g.localStorage = g.sessionStorage = { getItem: function(){return null;}, "
    "setItem: function(){}, removeItem: function(){} };\n"
    "  g.setTimeout = g.setInterval = function(){ return 1; };\n"
    "  g.clearTimeout = g.clearInterval = function(){};\n"
    "  g.requestAnimationFrame = function(){ return 1; };\n"
    "  g.addEventListener = g.removeEventListener = function(){};\n"
    "  g.matchMedia = function(){ return { matches: false, addListener: "
    "function(){}, addEventListener: function(){} }; };\n"
    "  g.getComputedStyle = function(){ return mk('style'); };\n"
    "  ['HTMLElement','Element','Node','Event','CustomEvent','MutationObserver',"
    "'IntersectionObserver','ResizeObserver','XMLHttpRequest','Image',"
    "'URLSearchParams','URL','Blob','FormData','Headers','Request','Response',"
    "'AbortController','TextEncoder','TextDecoder','DOMParser','Worker']"
    ".forEach(function(n){ if(!(n in g)) g[n] = mk(n); });\n"
    "  g.fetch = function(){ return new Promise(function(){}); };\n"
    "})(globalThis);\n";

/* ---- the built-in micro benchmark ---------------------------------------- */

/*
 * Five small, fixed workloads.  Each prints its own time; the same lines on
 * the PC give the speed ratio that turns a desktop measurement into a board
 * estimate.
 */
static const char k_micro[] =
    "function t(name, f){ var a=Date.now(); var r=f(); "
    "  console.log('  '+name+' '+(Date.now()-a)+' ms', r); }\n"
    "t('fib(22)      ', function(){ function fib(n){return n<2?n:fib(n-1)+fib(n-2);} return fib(22); });\n"
    "t('objects 20k  ', function(){ var a=[]; for(var i=0;i<20000;i++) a.push({id:i,name:'n'+i,v:i*2}); "
    "  var s=0; for(var j=0;j<a.length;j++) s+=a[j].v; return s; });\n"
    "t('strings 20k  ', function(){ var p=[]; for(var i=0;i<20000;i++) p.push('<li class=\"x\">'+i+'</li>'); "
    "  return p.join('').length; });\n"
    "t('JSON 200 KB  ', function(){ var o=[]; for(var i=0;i<2000;i++) o.push({a:i,b:'text '+i,c:[1,2,3],d:{e:true}}); "
    "  var s=JSON.stringify(o); return JSON.parse(s).length+' '+s.length; });\n"
    "t('regexp 2k    ', function(){ var s='<div class=\"a b\" id=\"q\">hello</div>'; var n=0; "
    "  for(var i=0;i<2000;i++){ var m=/class=\"([^\"]*)\"/.exec(s); n+=m[1].length; } return n; });\n"
    "t('closures 50k ', function(){ var fs=[]; for(var i=0;i<50000;i++) fs.push((function(k){return function(){return k;};})(i)); "
    "  var s=0; for(var j=0;j<fs.length;j+=10) s+=fs[j](); return s; });\n";

static void report_exception(JSContext *ctx)
{
    JSValue e = JS_GetException(ctx);
    const char *s = JS_ToCString(ctx, e);
    out("exception: %.160s\n", s ? s : "?");
    if (s) {
        JS_FreeCString(ctx, s);
    }
    if (JS_IsObject(e)) {
        JSValue st = JS_GetPropertyStr(ctx, e, "stack");
        const char *t = JS_ToCString(ctx, st);
        if (t && *t) {
            out("    at %.200s\n", t);
        }
        if (t) {
            JS_FreeCString(ctx, t);
        }
        JS_FreeValue(ctx, st);
        int32_t line = 0, col = 0;
        JSValue v = JS_GetPropertyStr(ctx, e, "lineNumber");
        JS_ToInt32(ctx, &line, v);
        JS_FreeValue(ctx, v);
        v = JS_GetPropertyStr(ctx, e, "columnNumber");
        JS_ToInt32(ctx, &col, v);
        JS_FreeValue(ctx, v);
        if (line || col) {
            out("    line %d column %d\n", (int)line, (int)col);
        }
    }
    JS_FreeValue(ctx, e);
}

static int run_pending(JSContext *ctx)
{
    JSContext *c;
    int n = 0;
    while (JS_ExecutePendingJob(JS_GetRuntime(ctx), &c) > 0) {
        n++;
    }
    return n;
}

static JSContext *new_context(JSRuntime *rt)
{
    JSContext *ctx = JS_NewContext(rt);
    JSValue g = JS_GetGlobalObject(ctx);
    JSValue con = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, con, "log",
                      JS_NewCFunction(ctx, js_log, "log", 1));
    JS_SetPropertyStr(ctx, con, "warn",
                      JS_NewCFunction(ctx, js_log, "warn", 1));
    JS_SetPropertyStr(ctx, con, "error",
                      JS_NewCFunction(ctx, js_log, "error", 1));
    JS_SetPropertyStr(ctx, g, "console", con);
    JS_FreeValue(ctx, g);
    return ctx;
}

static JSRuntime *s_rt;

/* Script buffers are engine source buffers: lazily compiled functions are
 * compiled from them later, without a copy. */
static char *read_file(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return NULL;
    }
    size_t cap = 64 * 1024, n = 0;
    char *buf = (char *)JS_NewSourceBuffer(s_rt, cap);
    for (;;) {
        if (buf == NULL) {
            fclose(f);
            return NULL;
        }
        size_t got = fread(buf + n, 1, cap - n, f);
        n += got;
        if (n < cap) {
            break;
        }
        cap *= 2;
        buf = (char *)JS_ResizeSourceBuffer(s_rt, buf, cap);
    }
    fclose(f);
    buf = (char *)JS_ResizeSourceBuffer(s_rt, buf, n);   /* to size */
    *len = n;
    return buf;
}

/* ---- running on the big stack -------------------------------------------- */

/*
 * Everything that touches the engine runs on a stack in extended memory
 * (onstack.S says why).  That stack must not reach a flash operation, so the
 * file is read before and the output is printed after: while on it, `out`
 * only appends to s_outbuf.
 */
#define BIG_STACK (256 * 1024)

typedef struct {
    JSRuntime *rt;
    const char *path;
    char *src;
    size_t len;
    unsigned budget_s;
    int micro;
} job_t;

static void bench_body(job_t *j)
{
    JSRuntime *rt = j->rt;
    const char *path = j->path;
    char *src = j->src;
    size_t len = j->len;

    JSContext *ctx = new_context(rt);
    if (j->micro) {
        out("micro:\n");
        uint64_t t0 = now_us();
        RESET_PEAK();
        JSValue r = JS_Eval(ctx, k_micro, sizeof k_micro - 1, "<micro>",
                            JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(r)) {
            out("  ");
            report_exception(ctx);
        }
        JS_FreeValue(ctx, r);
        out("  total %u ms, peak %u KB\n", (unsigned)((now_us() - t0) / 1000u),
            (unsigned)(s_peak / 1024));
        JS_FreeContext(ctx);
        JS_RunGC(rt);
        return;
    }

    JSValue r = JS_Eval(ctx, k_stub, sizeof k_stub - 1, "<stub>",
                        JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(r)) {
        report_exception(ctx);
    }
    JS_FreeValue(ctx, r);

    size_t live0 = s_live;
    RESET_PEAK();
    uint64_t t0 = now_us();
    JSValue fn = JS_EvalSourceBuffer(ctx, src, len, path,
                         JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    uint64_t t1 = now_us();
    unsigned ms = (unsigned)((t1 - t0) / 1000u);
    out("  compile %6u ms  %5u KB/s  bytecode+atoms %5u KB  peak %5u KB\n",
        ms, (unsigned)(ms ? (uint64_t)len * 1000u / 1024u / ms : 0),
        (unsigned)((s_live - live0) / 1024), (unsigned)((s_peak - live0) / 1024));
    if (JS_IsException(fn)) {
        /* An ES module (import/export at the top) is not a valid script;
         * compile it again as what it is.  Its imports are not resolved, so
         * a module is measured compile-only. */
        JSValue e = JS_GetException(ctx);
        const char *m = JS_ToCString(ctx, e);
        out("  (as a script: %.120s)\n", m ? m : "?");
        if (m) {
            JS_FreeCString(ctx, m);
        }
        JS_FreeValue(ctx, e);
        RESET_PEAK();
        t0 = now_us();
        fn = JS_EvalSourceBuffer(ctx, src, len, path,
                     JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
        t1 = now_us();
        ms = (unsigned)((t1 - t0) / 1000u);
        out("  module  %6u ms  %5u KB/s  bytecode+atoms %5u KB  peak %5u KB\n",
            ms, (unsigned)(ms ? (uint64_t)len * 1000u / 1024u / ms : 0),
            (unsigned)((s_live - live0) / 1024),
            (unsigned)((s_peak - live0) / 1024));
        if (JS_IsException(fn)) {
            out("  ");
            report_exception(ctx);
        }
        JS_FreeValue(ctx, fn);
        JS_FreeContext(ctx);
        JS_RunGC(rt);
        return;
    }
    if (s_dump) {
        JSMemoryUsage mu;
        JS_ComputeMemoryUsage(rt, &mu);
#ifdef JSBENCH_HOST
        JS_DumpMemoryUsage(stdout, &mu, rt);
#endif
        jsheap_stats_t hs;
        jsheap_stats(&hs);
        out("  heap: used %u KB, free %u KB, largest %u KB; engine counts %u KB"
            " in %u blocks\n", (unsigned)(hs.used / 1024),
            (unsigned)(hs.free / 1024), (unsigned)(hs.largest / 1024),
            (unsigned)(mu.malloc_size / 1024), (unsigned)mu.malloc_count);
        out("  atoms %u KB (%u)  strings %u KB  objects %u KB  functions %u KB"
            " (%u)  code %u KB  pc2line %u KB\n",
            (unsigned)(mu.atom_size / 1024), (unsigned)mu.atom_count,
            (unsigned)(mu.str_size / 1024), (unsigned)(mu.obj_size / 1024),
            (unsigned)(mu.js_func_size / 1024), (unsigned)mu.js_func_count,
            (unsigned)(mu.js_func_code_size / 1024),
            (unsigned)(mu.js_func_pc2line_size / 1024));
    }

    RESET_PEAK();
    s_deadline = now_us() + (uint64_t)j->budget_s * 1000000u;
    t0 = now_us();
    r = JS_EvalFunction(ctx, fn);
    int jobs = run_pending(ctx);
    t1 = now_us();
    s_deadline = 0;
    out("  run     %6u ms  jobs %d  live %u KB  peak %u KB  ",
        (unsigned)((t1 - t0) / 1000u), jobs, (unsigned)(s_live / 1024),
        (unsigned)(s_peak / 1024));
    if (JS_IsException(r)) {
        report_exception(ctx);
    } else {
        out("ok\n");
    }
    JS_FreeValue(ctx, r);

    t0 = now_us();
    JS_RunGC(rt);
    t1 = now_us();
    out("  gc      %6u ms  live %u KB\n", (unsigned)((t1 - t0) / 1000u),
        (unsigned)(s_live / 1024));
    JS_FreeContext(ctx);
    JS_RunGC(rt);
}

#ifdef JSBENCH_HOST
static void run_job(job_t *j)
{
    bench_body(j);
}
#else
extern void argon_call_on_stack(void *top, void (*fn)(void *), void *arg);

static char *s_stack;

static void on_stack(void *arg)
{
    job_t *j = (job_t *)arg;
    /* The engine measures its stack from here: the limit it enforces is
     * relative to the stack it is actually running on. */
    JS_UpdateStackTop(j->rt);
    bench_body(j);
}

static void run_job(job_t *j)
{
    s_buffering = 1;
    argon_call_on_stack(s_stack + BIG_STACK, on_stack, j);
    s_buffering = 0;
    out_flush();
}
#endif

#ifndef JSBENCH_HOST
/*
 * http://a.b.c.d[:port]/path into memory, HTTP/1.0 so the server closes and
 * the body is everything after the header.  Only for the measurement: the
 * files are bigger than C: has room for, and the board cannot reach a server
 * on the laptop (Windows refuses the inbound connection).
 */
static char *http_get(const char *url, size_t *len)
{
    const char *h = url + 7;
    const char *slash = strchr(h, '/');
    char host[64];
    size_t hl = slash ? (size_t)(slash - h) : strlen(h);
    if (hl >= sizeof host) {
        return NULL;
    }
    memcpy(host, h, hl);
    host[hl] = 0;
    uint16_t port = 80;
    char *colon = strchr(host, ':');
    if (colon) {
        *colon = 0;
        port = (uint16_t)atoi(colon + 1);
    }
    uint32_t addr = 0;
    if (g_ag_api->net == NULL || g_ag_api->net->resolve == NULL ||
        g_ag_api->net->resolve(host, &addr) != AG_OK) {
        out("%s: cannot resolve %s\n", url, host);
        return NULL;
    }
    ag_handle_t s = ag_tcp_connect(addr, port, 10000);
    if ((int32_t)s < 0) {
        out("%s: cannot connect (%d)\n", url, (int)s);
        return NULL;
    }
    char req[256];
    int n = snprintf(req, sizeof req, "GET %s HTTP/1.0\r\nHost: %s\r\n\r\n",
                     slash ? slash : "/", host);
    ag_net_send(s, req, (size_t)n);
    size_t cap = 256 * 1024, got = 0;
    char *buf = (char *)JS_NewSourceBuffer(s_rt, cap);
    uint64_t t0 = now_us();
    while (buf != NULL) {
        if (got == cap) {
            cap *= 2;
            buf = (char *)JS_ResizeSourceBuffer(s_rt, buf, cap);
            if (buf == NULL) {
                break;
            }
        }
        int32_t r = ag_net_recv(s, buf + got, cap - got);
        if (r <= 0) {
            break;
        }
        got += (size_t)r;
    }
    ag_net_close(s);
    if (buf == NULL) {
        out("%s: out of memory\n", url);
        return NULL;
    }
    buf[got] = 0;
    char *body = strstr(buf, "\r\n\r\n");
    if (body == NULL || strncmp(buf, "HTTP/1.", 7) != 0 ||
        strncmp(buf + 9, "200", 3) != 0) {
        out("%s: bad answer (%u bytes)\n", url, (unsigned)got);
        JS_FreeSourceBuffer(s_rt, buf);
        return NULL;
    }
    body += 4;
    *len = got - (size_t)(body - buf);
    memmove(buf, body, *len + 1);
    buf = (char *)JS_ResizeSourceBuffer(s_rt, buf, *len);   /* to size */
    unsigned ms = (unsigned)((now_us() - t0) / 1000u);
    out("  fetched %u KB in %u ms\n", (unsigned)(*len / 1024), ms);
    return buf;
}
#endif

static void bench_file(JSRuntime *rt, const char *path, unsigned budget_s)
{
    size_t len = 0;
#ifndef JSBENCH_HOST
    char *src = strncmp(path, "http://", 7) == 0 ? http_get(path, &len)
                                                 : read_file(path, &len);
#else
    char *src = read_file(path, &len);
#endif
    if (src == NULL) {
        out("%s: cannot read\n", path);
        return;
    }
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) {
        h = (h ^ (uint8_t)src[i]) * 16777619u;
    }
    out("%s: %u KB (%u bytes, fnv %08x)\n", path, (unsigned)(len / 1024),
        (unsigned)len, (unsigned)h);
    job_t j = {rt, path, src, len, budget_s, 0};
    run_job(&j);
    JS_FreeSourceBuffer(s_rt, src);
}

#ifdef JSBENCH_HOST
int main(int argc, char **argv)
#else
int ag_main(int argc, char **argv)
#endif
{
    unsigned budget_s = 60;
    size_t stack_kb = (BIG_STACK - 16 * 1024) / 1024;
#ifndef JSBENCH_HOST
    s_stack = (char *)malloc(BIG_STACK);
    if (s_stack == NULL) {
        out("no memory for the engine's stack\n");
        return 1;
    }
#endif
    /* The engine's heap: the biggest block the arena will give, less a
     * margin for the C library's own small needs (stdio buffers). */
    size_t region = 64u << 20;
    void *mem = NULL;
#ifndef JSBENCH_HOST
    region = 5000u * 1024u;
#endif
    while (region > (256u << 10) && (mem = malloc(region)) == NULL) {
        region -= 32u << 10;
    }
#ifndef JSBENCH_HOST
    if (mem != NULL) {
        free(mem);
        region -= 64u << 10;
        mem = malloc(region);
    }
#endif
    if (mem == NULL || jsheap_init(mem, region) != 0) {
        out("no memory for the engine's heap\n");
        return 1;
    }
    uint64_t t0 = now_us();
    JSRuntime *rt = JS_NewRuntime2(&k_mf, NULL);
    if (rt == NULL) {
        out("JS_NewRuntime failed\n");
        return 1;
    }
    JS_SetInterruptHandler(rt, interrupt, NULL);
    s_rt = rt;
    out("QuickJS-ng %s: runtime %u ms, %u KB; engine stack %u KB\n",
        JS_GetVersion(), (unsigned)((now_us() - t0) / 1000u),
        (unsigned)(s_live / 1024), (unsigned)stack_kb);

    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '/' && argv[i][1] == 't') {
            budget_s = (unsigned)atoi(argv[i] + 2);
            continue;
        }
        /* /d: say what the compiled code is made of */
        if (argv[i][0] == '/' && argv[i][1] == 'd') {
            s_dump = 1;
            continue;
        }
        /* /l0: compile every function at once (lazy compilation off) */
        if (argv[i][0] == '/' && argv[i][1] == 'l') {
            JS_SetLazyCompile(rt, atoi(argv[i] + 2));
            continue;
        }
        /* /mNN: the engine's heap limit in KB (a script that loops on the
         * stub must not take the whole machine). */
        if (argv[i][0] == '/' && argv[i][1] == 'm') {
            JS_SetMemoryLimit(rt, (size_t)atoi(argv[i] + 2) * 1024u);
            continue;
        }
        /* /sNN: the engine's stack limit in KB, to find what a bundle needs. */
        if (argv[i][0] == '/' && argv[i][1] == 's') {
            stack_kb = (size_t)atoi(argv[i] + 2);
            continue;
        }
        /* /u: the micro benchmark */
        if (argv[i][0] == '/' && argv[i][1] == 'u') {
            JS_SetMaxStackSize(rt, stack_kb * 1024u);
            job_t j = {rt, NULL, NULL, 0, budget_s, 1};
            run_job(&j);
            continue;
        }
        JS_SetMaxStackSize(rt, stack_kb * 1024u);
        bench_file(rt, argv[i], budget_s);
    }
    JS_FreeRuntime(rt);
    out("done\n");
    return 0;
}
