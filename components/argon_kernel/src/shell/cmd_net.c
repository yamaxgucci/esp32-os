/*
 * ArgonOS - net, wget, ftp.  (httpd left the firmware; it is HTTPD.AXE now.)
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <argon/port/config.h>

#if CONFIG_ARGON_ENABLE_NET

#include "shell/cmd_net.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <argon/console.h>
#include <argon/loader.h>
#include <argon/net.h>
#include <argon/netmsg.h>
#include <argon/path.h>

#include <argon/port/tls.h> /* AG_PORT_HAS_TLS */
#include <argon/shell.h>
#include <argon/vfs.h>

#include <argon/netprov.h>
#include <argon/port/mem.h>
#include <argon/port/net.h>
#include <argon/port/task.h>
#include <argon/port/time.h>

#include "net/netsvc.h"

static const char *strerr(ag_err_t err)
{
    return ag_loader_api()->sys->strerror(err);
}

/* ---------------------------------------------------------------------- */
/* net                                                                    */
/* ---------------------------------------------------------------------- */

/*
 * Exists even though `wifi` prints an address too: a board on a cable has no
 * `wifi` command at all (the radio is not in that image), and every network
 * question starts with "does this machine have an address".
 */
static int net_status(void)
{
    if (!ag_net_ready()) {
        ag_console_puts("no address\n");
        ag_console_puts(
            "  the interface may still be starting, or DHCP may have no "
            "answer\n");
        return 1;
    }

    uint32_t addr = 0;
    const ag_err_t err = ag_netprov_ifaddr(&addr);
    if (err != AG_OK) {
        ag_console_printf("address: %s\n", strerr(err));
        return 1;
    }

    char ip[16];
    (void)ag_ipv4_str(addr, ip, sizeof(ip));
    ag_console_printf("address %s  (via %s)\n", ip, ag_netprov_active());
    return 0;
}

/*
 * What the stack is holding.
 *
 * "The board has no memory and nothing is running" had no next question until
 * this existed: the driver frees its buffers, the application closes its
 * sockets, and forty kilobytes stay gone.  A connection the application has
 * finished with is not one the stack has finished with - with the far end's
 * window shut and its program gone, lwIP keeps the block and everything queued
 * on it and probes for ever - and `stalled` is the count of exactly those.
 */
static int net_sockets(void)
{
    ag_port_net_stats_t st;
    if (ag_port_net_stats(&st) != AG_OK) {
        ag_console_puts("sockets: the stack did not answer\n");
        return 1;
    }
    ag_console_printf("  %u open, %u listening, %u closing, %u bound\n",
                      (unsigned)st.active, (unsigned)st.listening,
                      (unsigned)st.time_wait, (unsigned)st.bound);
    ag_console_printf("  %u bytes waiting to go out", (unsigned)st.queued);
    if (st.stalled != 0u) {
        ag_console_printf(", %u of them to a peer that is taking nothing",
                          (unsigned)st.stalled);
    }
    ag_console_puts("\n");
    return 0;
}

int ag_cmd_net(int argc, char **argv)
{
    if (argc < 2) {
        return net_status();
    }

    if (ag_path_icmp(argv[1], "sockets") == 0) {
        return net_sockets();
    }

    if (ag_path_icmp(argv[1], "resolve") == 0) {
        if (argc < 3) {
            ag_console_puts("usage: net resolve <name>\n");
            return 1;
        }
        uint32_t       addr = 0;
        const ag_err_t err = ag_net_lookup(argv[2], &addr);
        if (err != AG_OK) {
            ag_console_printf("%s: %s\n", argv[2], strerr(err));
            return 1;
        }
        char ip[16];
        (void)ag_ipv4_str(addr, ip, sizeof(ip));
        ag_console_printf("%s is %s\n", argv[2], ip);
        return 0;
    }

    if (ag_path_icmp(argv[1], "wait") == 0) {
        /*
         * For a script.  A board that comes up and fetches something cannot
         * do it in the second after boot: the interface is up long before
         * DHCP has answered, and every command that needs an address would
         * otherwise fail once and work when typed by hand.
         */
        const unsigned secs =
            (argc > 2) ? (unsigned)strtoul(argv[2], NULL, 10) : 30u;
        const int64_t deadline = ag_port_us() + (int64_t)secs * 1000000;

        while (!ag_net_ready()) {
            if (ag_shell_interrupted()) {
                ag_console_puts("^C\n");
                return 1;
            }
            if (ag_port_us() > deadline) {
                ag_console_printf("no address after %us\n", secs);
                return 1;
            }
            ag_port_task_delay(ag_port_ms_to_ticks(100));
        }
        return net_status();
    }

    if (ag_path_icmp(argv[1], "use") == 0) {
        /*
         * Bind the network to a provider: the built-in stack, or a loaded .SYS
         * that drives an external radio.  With no name, say who is bound now.
         * Switching tears down the sockets the old one held, so it is a
         * deliberate act, not something a script does mid-transfer.
         */
        if (argc < 3) {
            ag_console_printf("network is via %s\n", ag_netprov_active());
            ag_console_puts("usage: net use <device|builtin>\n");
            return 0;
        }
        const ag_err_t err = ag_netprov_use_device(argv[2]);
        if (err != AG_OK) {
            ag_console_printf("net use %s: %s\n", argv[2], strerr(err));
            return 1;
        }
        ag_console_printf("network is via %s\n", ag_netprov_active());
        return 0;
    }

    ag_console_puts(
        "usage: net [wait [seconds] | resolve <name> | use <device> "
        "| sockets]\n");
    return 1;
}

/* ---------------------------------------------------------------------- */
/* wget                                                                   */
/* ---------------------------------------------------------------------- */

/*
 * The name a URL implies, when nobody said where to put the file.
 *
 * The last segment of the path, decoded, with the query cut off first - and
 * "index.htm" when the URL names a directory, because a file has to be called
 * something and that is the name the same page has everywhere else.
 */
static void name_from_url(const ag_url_t *u, char out[AG_URL_PATH_MAX + 1])
{
    snprintf(out, AG_URL_PATH_MAX + 1, "%s", u->path);

    char *q = strchr(out, '?');
    if (q != NULL) {
        *q = '\0';
    }
    (void)ag_pct_decode(out);

    const char *slash = strrchr(out, '/');
    if (slash != NULL) {
        memmove(out, slash + 1, strlen(slash + 1) + 1u);
    }
    if (out[0] == '\0') {
        snprintf(out, AG_URL_PATH_MAX + 1, "index.htm");
    }
}

/*
 * What wget remembers while the transfer runs.  On the heap: under it are TLS,
 * FAT and the card's driver, and the CYD's prompt has 8 KB for all of them.
 */
typedef struct {
    ag_url_t u;
    char     name[AG_URL_PATH_MAX + 1];
    char     dest[AG_PATH_MAX];
    char     tmp[AG_PATH_MAX];
} wget_t;

static int wget_run(wget_t *w, int argc, char **argv);

int ag_cmd_wget(int argc, char **argv)
{
    if (argc < 2) {
        ag_console_puts("usage: wget <url> [file]\n");
#if AG_PORT_HAS_TLS
        ag_console_puts("  http://, https:// and ftp://\n");
#else
        ag_console_puts("  http:// and ftp:// - no TLS in this build, so no "
                        "https\n");
#endif
        return 1;
    }

    wget_t *w = ag_port_alloc(sizeof(*w), AG_MEM_FAST | AG_MEM_BYTE);
    if (w == NULL) {
        ag_console_puts("not enough memory for a transfer\n");
        return 1;
    }
    const int rc = wget_run(w, argc, argv);
    ag_port_free(w);
    return rc;
}

static int wget_run(wget_t *w, int argc, char **argv)
{
    const ag_err_t uerr = ag_url_parse(argv[1], &w->u);
    if (uerr == -AG_ENOTSUP) {
#if AG_PORT_HAS_TLS
        ag_console_printf("%s: this system speaks http, https and ftp only\n",
                          argv[1]);
#else
        ag_console_printf("%s: this system speaks http and ftp only "
                          "(no TLS for https)\n",
                          argv[1]);
#endif
        return 1;
    }
    if (uerr != AG_OK) {
        ag_console_printf("%s: %s\n", argv[1], strerr(uerr));
        return 1;
    }

    /* Where the bytes go.  A directory as the destination means "in there
     * under the name the URL implies", which is what copy does too. */
    name_from_url(&w->u, w->name);

    ag_err_t err = ag_path_resolve((argc > 2) ? argv[2] : w->name,
                                   ag_shell_cwd(), w->dest, sizeof(w->dest));
    if (err != AG_OK) {
        ag_console_printf("%s: %s\n", (argc > 2) ? argv[2] : w->name,
                          strerr(err));
        return 1;
    }

    ag_stat_t st;
    if (ag_vfs_stat(w->dest, NULL, &st) == AG_OK && (st.attr & AG_A_DIR) != 0) {
        if (ag_path_join(w->dest, w->name, w->tmp, sizeof(w->tmp)) != AG_OK) {
            ag_console_puts("that path is too long\n");
            return 1;
        }
        snprintf(w->dest, sizeof(w->dest), "%s", w->tmp);
    }

    if (strcmp(w->u.scheme, "ftp") == 0) {
        err = ag_ftp_fetch(&w->u, w->dest);
    } else {
        err = ag_http_fetch(argv[1], w->dest);
    }

    if (err != AG_OK) {
        return 1;
    }

    ag_shell_dos_path(w->dest, w->tmp, sizeof(w->tmp));
    ag_console_printf("saved %s\n", w->tmp);
    return 0;
}

/* ---------------------------------------------------------------------- */
/* ftp                                                                    */
/* ---------------------------------------------------------------------- */

int ag_cmd_ftp(int argc, char **argv)
{
    if (argc < 2) {
        ag_console_puts("usage: ftp <host|ftp://[user[:pass]@]host[/dir]> "
                        "[user] [password]\n");
        return 1;
    }

    ag_url_t u;
    if (strstr(argv[1], "://") != NULL) {
        const ag_err_t err = ag_url_parse(argv[1], &u);
        if (err != AG_OK || strcmp(u.scheme, "ftp") != 0) {
            ag_console_printf("%s: not an ftp address\n", argv[1]);
            return 1;
        }
    } else {
        /*
         * A bare host is the common case at a prompt, and "host:port" is the
         * second commonest - so it is taken here rather than left to fail as a
         * name that cannot be resolved, which is what it looks like otherwise.
         */
        memset(&u, 0, sizeof(u));
        snprintf(u.scheme, sizeof(u.scheme), "ftp");
        u.port = 21;
        u.path[0] = '\0';

        char host[AG_URL_HOST_MAX + 16];
        if ((size_t)snprintf(host, sizeof(host), "%s", argv[1]) >=
            sizeof(host)) {
            ag_console_puts("that host name is too long\n");
            return 1;
        }
        char *colon = strchr(host, ':');
        if (colon != NULL) {
            *colon++ = '\0';
            const long port = strtol(colon, NULL, 10);
            if (port < 1 || port > 65535) {
                ag_console_printf("%s: not a port\n", colon);
                return 1;
            }
            u.port = (uint16_t)port;
        }
        if ((size_t)snprintf(u.host, sizeof(u.host), "%s", host) >=
            sizeof(u.host)) {
            ag_console_puts("that host name is too long\n");
            return 1;
        }
    }

    if (argc > 2) {
        snprintf(u.user, sizeof(u.user), "%s", argv[2]);
        u.pass[0] = '\0';
    }
    if (argc > 3) {
        snprintf(u.pass, sizeof(u.pass), "%s", argv[3]);
    }

    return (ag_ftp_run(&u, ag_shell_cwd()) == AG_OK) ? 0 : 1;
}

#endif /* CONFIG_ARGON_ENABLE_NET */
