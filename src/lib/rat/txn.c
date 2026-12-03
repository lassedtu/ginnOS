/**
 * @file txn.c
 * @brief librat: transactions. a change is a list of operations in the
 *        file var/lib/rat/transaction, done in order.
 *
 * the file has one operation on each line, between a first line and an
 * "end" line:
 *
 *     rat-transaction 1
 *     note install lua 5.4.9-1
 *     mkdir 0755 usr/share/lua
 *     move f3a9... usr/bin/lua        (a file or link of the stage folder)
 *     remove usr/bin/old              (a file or link)
 *     rmdir usr/share/old             (only if it is empty)
 *     record lua                      (stage/record replaces installed/lua)
 *     unrecord lua                    (installed/lua is removed)
 *     end
 *
 * each operation gives the same result when it is done again (a move
 * whose source is gone is done, a remove of a missing path is done), so
 * an interrupted list is finished by doing all of it again.
 */

#include "internal.h"

#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define TXN_FILE  RAT_DB_DIR "/transaction"
#define TXN_FIRST "rat-transaction 1\n"

int rat_test_stop_after = -1;

void rat_txn_init(rat_txn_t *txn)
{
    memset(txn, 0, sizeof(*txn));
}

void rat_txn_free(rat_txn_t *txn)
{
    free(txn->text);
    memset(txn, 0, sizeof(*txn));
}

int rat_txn_add(rat_txn_t *txn, const char *format, ...)
{
    for (;;)
    {
        size_t room = txn->capacity - txn->used;
        va_list args;
        va_start(args, format);
        int n = txn->text ? vsnprintf(txn->text + txn->used, room, format, args) : -1;
        va_end(args);
        if (n >= 0 && (size_t)n + 1 < room)
        {
            txn->used += (size_t)n;
            txn->text[txn->used++] = '\n';
            txn->text[txn->used] = '\0';
            return 0;
        }
        size_t bigger = txn->capacity ? txn->capacity * 2 : 4096;
        if (n >= 0 && (size_t)n + 2 > bigger - txn->used)
        {
            bigger = txn->used + (size_t)n + 4096;
        }
        char *grown = realloc(txn->text, bigger);
        if (!grown)
        {
            return -1;
        }
        if (!txn->text)
        {
            grown[0] = '\0';
        }
        txn->text = grown;
        txn->capacity = bigger;
    }
}

/** the rest of a line after "word " */
static const char *argument(const char *line, const char *word)
{
    size_t n = strlen(word);
    return strncmp(line, word, n) == 0 && line[n] == ' ' ? line + n + 1 : NULL;
}

/** split "first rest" at the first space. @return rest, or NULL */
static char *split(char *text)
{
    char *space = strchr(text, ' ');
    if (!space)
    {
        return NULL;
    }
    *space = '\0';
    return space + 1;
}

static int op_mkdir(rat_t *rat, char *args, rat_error_t *err)
{
    char *rel = split(args);
    char *end;
    unsigned long mode = strtoul(args, &end, 8);
    if (!rel || *end != '\0' || mode > 0777)
    {
        return rat_fail(err, "the transaction file is damaged (mkdir)");
    }
    char *path = rat_path(rat, rel);
    if (!path)
    {
        return rat_fail(err, "out of memory");
    }
    int result = 0;
    struct stat st;
    if (mkdir(path, (mode_t)mode) == 0)
    {
        chmod(path, (mode_t)mode); // the umask can have removed bits
    }
    else if (errno != EEXIST || lstat(path, &st) != 0 || !S_ISDIR(st.st_mode))
    {
        result = rat_fail(err, "cannot make the folder /%s: %s", rel,
                          errno == EEXIST ? "a file is in the way" : strerror(errno));
    }
    free(path);
    return result;
}

static int op_move(rat_t *rat, char *args, rat_error_t *err)
{
    char *rel = split(args);
    if (!rel || strlen(args) != RAT_STAGE_NAME_MAX - 1 || strchr(args, '/'))
    {
        return rat_fail(err, "the transaction file is damaged (move)");
    }
    char stage_rel[RAT_STAGE_NAME_MAX + 32];
    snprintf(stage_rel, sizeof(stage_rel), RAT_DB_DIR "/stage/%s", args);
    char *from = rat_path(rat, stage_rel);
    char *to = rat_path(rat, rel);
    int result = 0;
    struct stat st;
    if (!from || !to)
    {
        result = rat_fail(err, "out of memory");
    }
    else if (lstat(from, &st) == 0 && rename(from, to) != 0)
    {
        result = rat_fail(err, "cannot put /%s in place: %s", rel, strerror(errno));
    }
    free(from);
    free(to);
    return result;
}

static int op_remove(rat_t *rat, const char *rel, bool folder, rat_error_t *err)
{
    char *path = rat_path(rat, rel);
    if (!path)
    {
        return rat_fail(err, "out of memory");
    }
    int result = 0;
    struct stat st;
    if (folder)
    {
        // a folder that is not empty stays: something else uses it. ENOTDIR:
        // an upgrade that is done again finds the file that took its place
        if (rmdir(path) != 0 && errno != ENOENT && errno != ENOTEMPTY && errno != EEXIST &&
            errno != ENOTDIR)
        {
            result = rat_fail(err, "cannot remove the folder /%s: %s", rel, strerror(errno));
        }
    }
    else if (lstat(path, &st) == 0 && S_ISDIR(st.st_mode))
    {
        // an upgrade that is done again finds the folder that took its place
    }
    else if (unlink(path) != 0 && errno != ENOENT)
    {
        result = rat_fail(err, "cannot remove /%s: %s", rel, strerror(errno));
    }
    free(path);
    return result;
}

static int op_record(rat_t *rat, const char *name, bool add, rat_error_t *err)
{
    if (!rat_name_ok(name))
    {
        return rat_fail(err, "the transaction file is damaged (record)");
    }
    char rel[128];
    snprintf(rel, sizeof(rel), RAT_DB_DIR "/installed/%s", name);
    char *record = rat_path(rat, rel);
    char *stage = rat_path(rat, RAT_DB_DIR "/stage/record");
    int result = 0;
    struct stat st;
    if (!record || !stage)
    {
        result = rat_fail(err, "out of memory");
    }
    else if (!add)
    {
        if (rat_remove_tree(record) != 0)
        {
            result = rat_fail(err, "cannot remove the record of %s: %s", name, strerror(errno));
        }
    }
    else if (lstat(stage, &st) == 0 &&
             (rat_remove_tree(record) != 0 || rename(stage, record) != 0))
    {
        // the old record goes first (an upgrade); while stage/record is
        // there, the operation is not done, so a power cut here is safe
        result = rat_fail(err, "cannot write the record of %s: %s", name, strerror(errno));
    }
    free(record);
    free(stage);
    return result;
}

/** do one line of the list */
static int run_line(rat_t *rat, char *line, rat_error_t *err)
{
    char *args;
    if ((args = (char *)argument(line, "note")) != NULL)
    {
        return 0;
    }
    if ((args = (char *)argument(line, "mkdir")) != NULL)
    {
        return op_mkdir(rat, args, err);
    }
    if ((args = (char *)argument(line, "move")) != NULL)
    {
        return op_move(rat, args, err);
    }
    if ((args = (char *)argument(line, "remove")) != NULL)
    {
        return op_remove(rat, args, false, err);
    }
    if ((args = (char *)argument(line, "rmdir")) != NULL)
    {
        return op_remove(rat, args, true, err);
    }
    if ((args = (char *)argument(line, "record")) != NULL)
    {
        return op_record(rat, args, true, err);
    }
    if ((args = (char *)argument(line, "unrecord")) != NULL)
    {
        return op_record(rat, args, false, err);
    }
    return rat_fail(err, "the transaction file has an unknown operation");
}

/**
 * do all operations of a list. the text is changed (lines are cut).
 * @param note_out gets the text of the note line (in text), or NULL.
 */
static int run_list(rat_t *rat, char *text, const char **note_out, rat_error_t *err)
{
    if (strncmp(text, TXN_FIRST, strlen(TXN_FIRST)) != 0)
    {
        return rat_fail(err, "the transaction file is damaged (first line)");
    }
    size_t length = strlen(text);
    if (length < 5 || strcmp(text + length - 4, "end\n") != 0 || text[length - 5] != '\n')
    {
        return rat_fail(err, "the transaction file is damaged (no end)");
    }
    text[length - 4] = '\0';
    *note_out = NULL;
    int done = 0;
    for (char *line = text + strlen(TXN_FIRST); *line;)
    {
        char *newline = strchr(line, '\n');
        *newline = '\0';
        if (!*note_out)
        {
            *note_out = argument(line, "note");
        }
        if (rat_test_stop_after >= 0 && done++ == rat_test_stop_after)
        {
            return rat_fail(err, "stopped for a test");
        }
        if (run_line(rat, line, err) != 0)
        {
            return -1;
        }
        line = newline + 1;
    }
    return 0;
}

/** remove the transaction file and the stage folder */
static int finish(rat_t *rat, rat_error_t *err)
{
    char *txn = rat_path(rat, TXN_FILE);
    char *stage = rat_path(rat, RAT_DB_DIR "/stage");
    int result = 0;
    if (!txn || !stage)
    {
        result = rat_fail(err, "out of memory");
    }
    else if ((unlink(txn) != 0 && errno != ENOENT) || rat_remove_tree(stage) != 0)
    {
        result = rat_fail(err, "cannot clean up after the change: %s", strerror(errno));
    }
    free(txn);
    free(stage);
    return result;
}

int rat_txn_commit(rat_t *rat, rat_txn_t *txn, const char *note, rat_error_t *err)
{
    const char *body = txn->text ? txn->text : "";
    size_t size = strlen(TXN_FIRST) + strlen(note) + strlen(body) + 16;
    rat_txn_t list = {.text = malloc(size), .capacity = size};
    if (!list.text)
    {
        return rat_fail(err, "out of memory");
    }
    snprintf(list.text, size, "%snote %s\n%send\n", TXN_FIRST, note, body);

    char *path = rat_path(rat, TXN_FILE);
    if (!path)
    {
        rat_txn_free(&list);
        return rat_fail(err, "out of memory");
    }
    int result = rat_write_file(path, list.text, strlen(list.text), 0600);
    free(path);
    if (result != 0)
    {
        result = rat_fail(err, "cannot write the transaction file: %s", strerror(errno));
        rat_txn_free(&list);
        return result;
    }

    // from here the change is made: when it stops, the next rat finishes it
    const char *ignored;
    result = run_list(rat, list.text, &ignored, err);
    rat_txn_free(&list);
    if (result != 0)
    {
        size_t n = strlen(err->message);
        snprintf(err->message + n, sizeof(err->message) - n,
                 ". The change is not complete: run rat again as root to finish it");
        return -1;
    }
    return finish(rat, err);
}

int rat_recover(rat_t *rat, rat_error_t *err)
{
    rat->recovered[0] = '\0';
    char *path = rat_path(rat, TXN_FILE);
    if (!path)
    {
        return rat_fail(err, "out of memory");
    }
    char *text = rat_read_file(path, 64u * 1024 * 1024, NULL);
    int e = errno;
    free(path);
    if (!text && e != ENOENT)
    {
        return rat_fail(err, "cannot read the transaction file: %s", strerror(e));
    }

    if (text)
    {
        const char *note = NULL;
        int result = run_list(rat, text, &note, err);
        if (result == 0)
        {
            snprintf(rat->recovered, sizeof(rat->recovered),
                     "finished a change that was interrupted (%s)", note ? note : "no note");
        }
        free(text);
        if (result != 0)
        {
            return -1;
        }
        return finish(rat, err);
    }

    // no list: a change stopped before it started, so its stage folder goes
    char *stage = rat_path(rat, RAT_DB_DIR "/stage");
    struct stat st;
    if (!stage)
    {
        return rat_fail(err, "out of memory");
    }
    int result = 0;
    if (lstat(stage, &st) == 0)
    {
        if (rat_remove_tree(stage) != 0)
        {
            result = rat_fail(err, "cannot remove the stage folder: %s", strerror(errno));
        }
        else
        {
            snprintf(rat->recovered, sizeof(rat->recovered),
                     "removed the files of a change that was stopped before it started");
        }
    }
    free(stage);
    return result;
}

bool rat_txn_pending(const rat_t *rat)
{
    char *path = rat_path(rat, TXN_FILE);
    struct stat st;
    bool pending = path && lstat(path, &st) == 0;
    free(path);
    return pending;
}
