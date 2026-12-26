/*
 * ArgonOS - unzip: list or extract a ZIP archive (store / deflate).
 *
 *   unzip archive.zip           list
 *   unzip archive.zip dest\     extract into dest
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "shell/cmd_unzip.h"

#include <stdio.h>
#include <string.h>

#include <argon/console.h>
#include <argon/path.h>
#include <argon/shell.h>
#include <argon/vfs.h>

#include <argon/port/mem.h>
#include <argon/port/sync.h>
#include <argon/port/task.h>

#include "miniz.h"

/* What is read from the archive at a time. */
#define AG_UNZIP_CHUNK 4096

/*
 * The stack miniz opens an archive on.  mz_zip_reader_read_central_dir keeps
 * a 4 KB buffer in its own frame - 4240 bytes - and the archive is read
 * through the VFS, FAT and the card's driver from underneath it.  The CYD's
 * prompt has 8 KB in all ([stacks] shell) and has spent half of it by the
 * time a command runs, so `unzip a:\x.zip` - only to list it - went through
 * the end of the shell's stack and took the board with it (26 Dec 2026).
 *
 * The buffer is miniz's and miniz is not edited here (its README), so that one
 * call gets a stack of its own, for as long as the call lasts.  Everything
 * after it is small, and stays on the caller's.
 */
#define AG_UNZIP_OPEN_STACK 8192u
#define AG_UNZIP_PRIORITY   1u /* the prompt's own */

typedef struct {
    ag_handle_t h;
} zip_io_t;

/* Everything about a run that is too big for the caller's stack: 1.1 KB of
 * miniz's description of an entry, and four paths. */
typedef struct {
    zip_io_t                 io;
    mz_zip_archive           zip;
    mz_zip_archive_file_stat st;
    char                     path[AG_PATH_MAX]; /* the archive, then dest */
    char                     rel[AG_PATH_MAX];
    char                     out[AG_PATH_MAX];
    char                     dir[AG_PATH_MAX];  /* mkdir_parents works in it */
} unzip_t;

static void *ag_mz_alloc(void *opaque, size_t items, size_t size)
{
    (void)opaque;
    const size_t n = items * size;
    void *p = ag_port_alloc(n, AG_MEM_SLOW | AG_MEM_BYTE);
    if (p == NULL) {
        p = ag_port_alloc(n, AG_MEM_FAST | AG_MEM_BYTE);
    }
    return p;
}

static void ag_mz_free(void *opaque, void *addr)
{
    (void)opaque;
    ag_port_free(addr);
}

static void *ag_mz_realloc(void *opaque, void *addr, size_t items, size_t size)
{
    (void)opaque;
    const size_t n = items * size;
    void *p = ag_port_realloc(addr, n, AG_MEM_SLOW | AG_MEM_BYTE);
    if (p == NULL && n > 0) {
        p = ag_port_realloc(addr, n, AG_MEM_FAST | AG_MEM_BYTE);
    }
    return p;
}

static size_t zip_read(void *opaque, mz_uint64 file_ofs, void *buf, size_t n)
{
    zip_io_t *io = (zip_io_t *)opaque;
    if (ag_vfs_seek(io->h, (int64_t)file_ofs, AG_SEEK_SET) < 0) {
        return 0;
    }
    size_t got = 0;
    while (got < n) {
        const int32_t r = ag_vfs_read(io->h, (uint8_t *)buf + got, n - got);
        if (r < 0) {
            return got;
        }
        if (r == 0) {
            break;
        }
        got += (size_t)r;
    }
    return got;
}

static void print_err(const char *what, const char *detail)
{
    if (detail != NULL && detail[0] != '\0') {
        ag_console_printf("%s: %s\n", what, detail);
    } else {
        ag_console_printf("%s\n", what);
    }
}

/* Reject absolute paths, drive letters, and ".." components (zip-slip). */
static bool entry_path_safe(const char *name)
{
    if (name == NULL || name[0] == '\0') {
        return false;
    }
    if (name[0] == '/' || name[0] == '\\') {
        return false;
    }
    if (((name[0] >= 'A' && name[0] <= 'Z') ||
         (name[0] >= 'a' && name[0] <= 'z')) &&
        name[1] == ':') {
        return false;
    }

    const char *p = name;
    while (*p != '\0') {
        if (p[0] == '.' && p[1] == '.' &&
            (p[2] == '/' || p[2] == '\\' || p[2] == '\0')) {
            return false;
        }
        while (*p != '\0' && *p != '/' && *p != '\\') {
            p++;
        }
        while (*p == '/' || *p == '\\') {
            p++;
        }
    }
    return true;
}

/* Copy name with backslashes → slashes into out. */
static void normalize_entry_name(const char *name, char *out, size_t outlen)
{
    size_t i = 0;
    for (; name[i] != '\0' && i + 1 < outlen; i++) {
        out[i] = (name[i] == '\\') ? '/' : name[i];
    }
    out[i] = '\0';
    /* Drop trailing slash for file join (directories handled separately). */
    while (i > 0 && out[i - 1] == '/') {
        out[--i] = '\0';
    }
}

/* Creates the directory `tmp` names and every one above it.  Works in place,
 * and leaves `tmp` as it was. */
static ag_err_t mkdir_parents(char *tmp)
{

    /* Skip leading slash of absolute path; create each intermediate. */
    char *p = tmp;
    if (*p == '/') {
        p++;
    }
    for (; *p != '\0'; p++) {
        if (*p != '/') {
            continue;
        }
        *p = '\0';
        ag_stat_t st;
        if (ag_vfs_stat(tmp, NULL, &st) != AG_OK) {
            const ag_err_t err = ag_vfs_mkdir(tmp, NULL);
            if (err != AG_OK && err != -AG_EEXIST) {
                *p = '/';
                return err;
            }
        }
        *p = '/';
    }

    ag_stat_t st;
    if (ag_vfs_stat(tmp, NULL, &st) == AG_OK && (st.attr & AG_A_DIR)) {
        return AG_OK;
    }
    const ag_err_t err = ag_vfs_mkdir(tmp, NULL);
    return (err == -AG_EEXIST) ? AG_OK : err;
}

static const char *method_name(mz_uint16 method)
{
    if (method == 0) {
        return "store";
    }
    if (method == 8) {
        return "deflate";
    }
    return "other";
}

static int list_archive(unzip_t *u)
{
    const mz_uint n = mz_zip_reader_get_num_files(&u->zip);
    for (mz_uint i = 0; i < n; i++) {
        if (ag_shell_interrupted()) {
            return 1;
        }
        if (!mz_zip_reader_file_stat(&u->zip, i, &u->st)) {
            print_err("unzip", "cannot read entry");
            return 1;
        }
        if (u->st.m_is_directory) {
            ag_console_printf("  %10s  %-8s  %s\n", "<DIR>", "",
                              u->st.m_filename);
        } else {
            ag_console_printf("  %10llu  %-8s  %s\n",
                              (unsigned long long)u->st.m_uncomp_size,
                              method_name(u->st.m_method), u->st.m_filename);
        }
    }
    ag_console_printf("%u file(s)\n", (unsigned)n);
    return 0;
}

/*
 * What unpacking one entry needs, taken before the output is opened: a board
 * that has no room for it must not have emptied the old file to find out.
 *
 * miniz's own iterator is not used.  It asks for a 64 KB read buffer on top of
 * the dictionary, which no board without PSRAM has in one piece.
 */
typedef struct {
    uint8_t            *in;   /* AG_UNZIP_CHUNK, compressed or stored bytes */
    tinfl_decompressor *inf;  /* NULL for a stored entry */
    uint8_t            *dict; /* the window; written out as it fills */
    size_t              dict_size;
} unpack_t;

static void unpack_free(unpack_t *b)
{
    ag_port_free(b->dict);
    ag_port_free(b->inf);
    ag_port_free(b->in);
}

static bool unpack_alloc(unpack_t *b, const mz_zip_archive_file_stat *st)
{
    memset(b, 0, sizeof(*b));
    if (st->m_method != 0) {
        /* Deflate reaches back 32 KB and no further than the start of the
         * file, so a small file makes do with a small window.  A power of
         * two: tinfl wraps in it by masking. */
        b->dict_size = 1024;
        while (b->dict_size < TINFL_LZ_DICT_SIZE &&
               b->dict_size < st->m_uncomp_size) {
            b->dict_size *= 2;
        }
        /* The one that needs a big hole goes first. */
        b->dict = ag_mz_alloc(NULL, 1, b->dict_size);
        b->inf = ag_mz_alloc(NULL, 1, sizeof(*b->inf));
    }
    b->in = ag_mz_alloc(NULL, 1, AG_UNZIP_CHUNK);
    if (b->in != NULL &&
        (st->m_method == 0 || (b->dict != NULL && b->inf != NULL))) {
        return true;
    }
    unpack_free(b);
    ag_console_printf("unzip: not enough memory for %s: needs %u KB, %u of it "
                      "in one piece; %u KB free, largest piece %u KB\n",
                      st->m_filename,
                      (unsigned)((b->dict_size + AG_UNZIP_CHUNK +
                                  ((st->m_method != 0) ? sizeof(*b->inf) : 0u) +
                                  1023u) / 1024u),
                      (unsigned)(((b->dict_size > AG_UNZIP_CHUNK)
                                      ? b->dict_size : AG_UNZIP_CHUNK) / 1024u),
                      (unsigned)(ag_port_mem_free(AG_MEM_BYTE) / 1024u),
                      (unsigned)(ag_port_mem_largest(AG_MEM_BYTE) / 1024u));
    return false;
}

static bool write_all(ag_handle_t out, const uint8_t *p, size_t n)
{
    while (n > 0) {
        const int32_t w = ag_vfs_write(out, p, n);
        if (w <= 0) {
            return false;
        }
        p += w;
        n -= (size_t)w;
    }
    return true;
}

/* Where the entry's bytes start, past its local header; 0 if it has none. */
static mz_uint64 entry_data_ofs(unzip_t *u)
{
    uint8_t h[30];
    if (zip_read(&u->io, u->st.m_local_header_ofs, h, sizeof(h)) != sizeof(h) ||
        memcmp(h, "PK\x03\x04", 4) != 0) {
        return 0;
    }
    const mz_uint64 ofs = u->st.m_local_header_ofs + sizeof(h) +
                          (h[26] | (h[27] << 8)) + (h[28] | (h[29] << 8));
    return (ofs + u->st.m_comp_size <= u->zip.m_archive_size) ? ofs : 0;
}

/* The entry's bytes into `out`.  NULL when all of them are there and the sum
 * agrees, otherwise what went wrong. */
static const char *unpack(unzip_t *u, unpack_t *b, ag_handle_t out)
{
    mz_uint64 at = entry_data_ofs(u);
    if (at == 0) {
        return "archive is damaged";
    }
    mz_uint64       left = u->st.m_comp_size; /* not read yet */
    const mz_uint64 want = u->st.m_uncomp_size;
    mz_uint64       total = 0;
    mz_ulong        crc = MZ_CRC32_INIT;
    size_t          have = 0, pos = 0; /* what is in b->in, and used of it */
    bool            done = false;

    if (b->inf != NULL) {
        tinfl_init(b->inf);
    } else {
        done = (left == 0);
    }
    while (!done) {
        if (ag_shell_interrupted()) {
            return "stopped";
        }
        if (pos == have && left > 0) {
            have = (left < AG_UNZIP_CHUNK) ? (size_t)left : AG_UNZIP_CHUNK;
            pos = 0;
            if (zip_read(&u->io, at, b->in, have) != have) {
                return "cannot read the archive";
            }
            at += have;
            left -= have;
        }

        const uint8_t *from = b->in;
        size_t         n = have;
        if (b->inf == NULL) {
            pos = have;
            done = (left == 0);
        } else {
            size_t       used = have - pos;
            const size_t w = (size_t)(total & (b->dict_size - 1u));
            n = b->dict_size - w;
            from = b->dict + w;
            const tinfl_status s =
                tinfl_decompress(b->inf, b->in + pos, &used, b->dict,
                                 b->dict + w, &n,
                                 (left > 0) ? TINFL_FLAG_HAS_MORE_INPUT : 0);
            pos += used;
            if (s < TINFL_STATUS_DONE) {
                return "archive is damaged";
            }
            done = (s == TINFL_STATUS_DONE);
        }
        total += n;
        if (total > want) {
            return "archive is damaged";
        }
        crc = mz_crc32(crc, from, n);
        if (!write_all(out, from, n)) {
            return "write failed (disk full?)";
        }
    }
    return (total == want && crc == u->st.m_crc32) ? NULL
                                                   : "archive is damaged";
}

/* `u->path` is the destination. */
static int extract_one(unzip_t *u, mz_uint index)
{
    mz_zip_archive_file_stat *st = &u->st;
    if (!mz_zip_reader_file_stat(&u->zip, index, st)) {
        print_err("unzip", "cannot read entry");
        return 1;
    }
    if (!entry_path_safe(st->m_filename)) {
        ag_console_printf("unzip: unsafe path: %s\n", st->m_filename);
        return 1;
    }

    normalize_entry_name(st->m_filename, u->rel, sizeof(u->rel));
    if (u->rel[0] == '\0') {
        return 0;
    }
    if (ag_path_join(u->path, u->rel, u->out, sizeof(u->out)) != AG_OK) {
        print_err("unzip", "path too long");
        return 1;
    }

    if (st->m_is_directory) {
        if (mkdir_parents(u->out) != AG_OK) {
            ag_console_printf("unzip: mkdir %s failed\n", u->out);
            return 1;
        }
        return 0;
    }

    if (!st->m_is_supported) {
        ag_console_printf("unzip: unsupported method for %s (%s)\n",
                          st->m_filename, method_name(st->m_method));
        return 1;
    }

    unpack_t b;
    if (!unpack_alloc(&b, st)) {
        return 1;
    }

    if (ag_path_dirname(u->out, u->dir, sizeof(u->dir)) == AG_OK &&
        strcmp(u->dir, "/") != 0 && mkdir_parents(u->dir) != AG_OK) {
        ag_console_printf("unzip: mkdir %s failed\n", u->dir);
        unpack_free(&b);
        return 1;
    }

    const ag_handle_t out =
        ag_vfs_open(u->out, NULL, AG_O_WRONLY | AG_O_CREATE | AG_O_TRUNC);
    if (out < 0) {
        ag_console_printf("unzip: cannot create %s\n", u->out);
        unpack_free(&b);
        return 1;
    }

    const char *why = unpack(u, &b, out);
    if (ag_vfs_close(out) != AG_OK && why == NULL) {
        why = "write failed (disk full?)";
    }
    unpack_free(&b);
    if (why != NULL) {
        /* Half a file under the right name looks like the file. */
        (void)ag_vfs_unlink(u->out, NULL);
        ag_console_printf("unzip: %s: %s\n", u->rel, why);
        return 1;
    }
    ag_console_printf("  %s\n", u->rel);
    return 0;
}

static int extract_archive(unzip_t *u)
{
    const mz_uint n = mz_zip_reader_get_num_files(&u->zip);
    int failures = 0;
    for (mz_uint i = 0; i < n; i++) {
        if (ag_shell_interrupted()) {
            return 1;
        }
        failures += extract_one(u, i);
    }
    if (failures == 0) {
        ag_console_printf("%u file(s) extracted\n", (unsigned)n);
    }
    return (failures != 0) ? 1 : 0;
}

typedef struct {
    mz_zip_archive *zip;
    mz_uint64       size;
    mz_bool         ok;
    ag_port_sem_t   done;
} open_job_t;

static void open_task(void *arg)
{
    open_job_t *j = (open_job_t *)arg;
    j->ok = mz_zip_reader_init(j->zip, j->size, 0);
    ag_port_sem_give(j->done);
    /* Its owner deletes it.  Deleting itself would leave the stack to the
     * idle task, some time later - and the caller wants that room now. */
    for (;;) {
        ag_port_task_delay(ag_port_ms_to_ticks(1000));
    }
}

/* mz_zip_reader_init on a stack that has room for it (AG_UNZIP_OPEN_STACK). */
static bool open_archive(mz_zip_archive *zip, mz_uint64 size)
{
    open_job_t j = {.zip = zip, .size = size};
    j.done = ag_port_sem_new_binary();
    if (j.done == NULL) {
        print_err("unzip", "out of memory");
        return false;
    }
    ag_port_task_t t = NULL;
    if (!ag_port_task_create(open_task, "unzip", AG_UNZIP_OPEN_STACK, &j,
                             AG_UNZIP_PRIORITY, AG_PORT_ANY_CORE, 0, &t)) {
        ag_port_sem_free(j.done);
        ag_console_printf("unzip: not enough memory: needs %u KB in one piece, "
                          "the largest is %u KB\n",
                          (unsigned)(AG_UNZIP_OPEN_STACK / 1024u),
                          (unsigned)(ag_port_mem_largest(AG_MEM_FAST |
                                                         AG_MEM_BYTE) / 1024u));
        return false;
    }
    (void)ag_port_sem_take(j.done, AG_PORT_FOREVER);
    while (ag_port_task_on_cpu(t)) {
        ag_port_task_delay(1);
    }
    ag_port_task_delete(t);
    ag_port_sem_free(j.done);
    if (!j.ok) {
        print_err("unzip", mz_zip_get_error_string(mz_zip_get_last_error(zip)));
    }
    return j.ok;
}

static int run(unzip_t *u, int argc, char **argv)
{
    if (ag_path_resolve(argv[1], ag_shell_cwd(), u->path, sizeof(u->path)) !=
        AG_OK) {
        print_err(argv[1], "invalid path");
        return 1;
    }

    ag_stat_t st;
    if (ag_vfs_stat(u->path, NULL, &st) != AG_OK) {
        print_err(argv[1], "file not found");
        return 1;
    }
    if (st.attr & AG_A_DIR) {
        print_err(argv[1], "is a directory");
        return 1;
    }

    u->io.h = ag_vfs_open(u->path, NULL, AG_O_RDONLY);
    if (u->io.h < 0) {
        print_err(argv[1], "cannot open");
        return 1;
    }

    mz_zip_zero_struct(&u->zip);
    u->zip.m_pAlloc = ag_mz_alloc;
    u->zip.m_pFree = ag_mz_free;
    u->zip.m_pRealloc = ag_mz_realloc;
    u->zip.m_pRead = zip_read;
    u->zip.m_pIO_opaque = &u->io;

    if (!open_archive(&u->zip, st.size)) {
        ag_vfs_close(u->io.h);
        return 1;
    }

    int rc = 1;
    if (argc == 2) {
        rc = list_archive(u);
    } else if (ag_path_resolve(argv[2], ag_shell_cwd(), u->path,
                               sizeof(u->path)) != AG_OK) {
        print_err(argv[2], "invalid path");
    } else if (ag_vfs_stat(u->path, NULL, &st) != AG_OK) {
        if (mkdir_parents(u->path) != AG_OK) {
            print_err(argv[2], "cannot create destination");
        } else {
            rc = extract_archive(u);
        }
    } else if (!(st.attr & AG_A_DIR)) {
        print_err(argv[2], "not a directory");
    } else {
        rc = extract_archive(u);
    }

    mz_zip_reader_end(&u->zip);
    ag_vfs_close(u->io.h);
    return rc;
}

int ag_cmd_unzip(int argc, char **argv)
{
    if (argc < 2 || argc > 3) {
        ag_console_printf("usage: unzip <archive.zip> [dest]\n");
        return 1;
    }

    unzip_t *u = ag_mz_alloc(NULL, 1, sizeof(*u));
    if (u == NULL) {
        print_err("unzip", "out of memory");
        return 1;
    }
    const int rc = run(u, argc, argv);
    ag_port_free(u);
    return rc;
}
