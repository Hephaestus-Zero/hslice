/*
 * scan.h - one entry point for every scanner both tools share: scan_decls(language, text) -> declarations.
 * hfind builds the index from it and hslice takes slice bounds from it, so a fresh index and an
 * edited file can never disagree.
 */
#ifndef HEPH_SCAN_H
#define HEPH_SCAN_H

#include "lean_scan.h"
#include "scan_c.h"
#include "scan_go.h"
#include "scan_py.h"
#include "scan_rs.h"
#include "scan_sh.h"
#include "scan_ts.h"

static inline void scan_lean_decls(const char *raw, size_t len, DeclVec *out) {
    static const DeclKind KIND[] = { DK_FN, DK_CLASS, DK_STRUCT, DK_TYPE, DK_ENUM, DK_CONST };
    LeanDecls ds = {0};
    lean_scan(raw, len, &ds);
    out->items = ds.len ? calloc((size_t)ds.len, sizeof(Decl)) : NULL;
    const char *cur = raw, *end = raw + len;
    int ln = 1;
    for (int i = 0; out->items && i < ds.len; i++) {
        const LeanDecl *l = &ds.items[i];
        while (ln < l->def_line) {
            const char *nl = memchr(cur, '\n', (size_t)(end - cur));
            if (!nl) break;
            cur = nl + 1;
            ln++;
        }
        const char *eol = memchr(cur, '\n', (size_t)(end - cur));
        Decl *d = &out->items[out->len++];
        d->start_line = l->start_line;
        d->def_line = l->def_line;
        d->end_line = l->end_line;
        d->kind = KIND[l->kind];
        snprintf(d->name, sizeof(d->name), "%s", l->name);
        decl_sig(raw, (size_t)(cur - raw), eol ? (size_t)(eol - raw) : len, d->sig, sizeof(d->sig));
    }
    out->cap = ds.len;
    free(ds.items);
}

typedef enum { SCAN_NONE = 0, SCAN_C, SCAN_TS, SCAN_TSX, SCAN_LEAN, SCAN_PY, SCAN_RS, SCAN_GO, SCAN_SH } ScanLang;

/* Scanner for a file name; SCAN_NONE when the type is not covered here. */
static inline ScanLang scan_lang(const char *path) {
    static const struct { const char *ext; ScanLang lang; } MAP[] = {
        { ".c", SCAN_C }, { ".h", SCAN_C }, { ".cc", SCAN_C }, { ".cpp", SCAN_C }, { ".cxx", SCAN_C },
        { ".hpp", SCAN_C }, { ".hh", SCAN_C }, { ".hxx", SCAN_C },
        { ".ts", SCAN_TS }, { ".mts", SCAN_TS }, { ".cts", SCAN_TS },
        { ".tsx", SCAN_TSX }, { ".jsx", SCAN_TSX }, { ".js", SCAN_TSX }, { ".mjs", SCAN_TSX }, { ".cjs", SCAN_TSX },
        { ".lean", SCAN_LEAN }, { ".py", SCAN_PY }, { ".pyi", SCAN_PY }, { ".rs", SCAN_RS }, { ".go", SCAN_GO },
        { ".sh", SCAN_SH }, { ".bash", SCAN_SH }, { ".zsh", SCAN_SH },
    };
    const char *dot = strrchr(path, '.');
    if (dot)
        for (size_t i = 0; i < sizeof(MAP) / sizeof(MAP[0]); i++)
            if (strcmp(dot, MAP[i].ext) == 0) return MAP[i].lang;
    return SCAN_NONE;
}

/* Scanner for an extensionless script, from its `#!` line. */
static inline ScanLang scan_lang_shebang(const char *raw, size_t len) {
    if (len < 4 || raw[0] != '#' || raw[1] != '!') return SCAN_NONE;
    char l[132];
    size_t n = 0;
    while (n < len && n < sizeof(l) - 1 && raw[n] != '\n') { l[n] = raw[n]; n++; }
    l[n] = '\0';
    if (strstr(l, "python")) return SCAN_PY;
    if (strstr(l, "bash") || strstr(l, "/sh") || strstr(l, "env sh") || strstr(l, "zsh")) return SCAN_SH;
    if (strstr(l, "node") || strstr(l, "deno") || strstr(l, "bun")) return SCAN_TSX;
    return SCAN_NONE;
}

/* `raw` must be NUL-terminated at `len`. The caller frees out->items. */
static inline void scan_decls(ScanLang lang, const char *raw, size_t len, DeclVec *out) {
    switch (lang) {
        case SCAN_C:    scan_c(raw, len, out); break;
        case SCAN_TS:   scan_ts(raw, len, false, out); break;
        case SCAN_TSX:  scan_ts(raw, len, true, out); break;
        case SCAN_LEAN: scan_lean_decls(raw, len, out); break;
        case SCAN_PY:   scan_py(raw, len, out); break;
        case SCAN_RS:   scan_rs(raw, len, out); break;
        case SCAN_GO:   scan_go(raw, len, out); break;
        case SCAN_SH:   scan_sh(raw, len, out); break;
        case SCAN_NONE: break;
    }
}

#endif
