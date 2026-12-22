/*
 * scan_tok.h - tokenizer and declaration list shared by the brace-language scanners (scan_c.h, scan_ts.h).
 *
 * Tokens carry their line and, for brackets, the index of the matching bracket, so the scanners
 * can step over any nested region in O(1). Comments never become tokens.
 */
#ifndef HEPH_SCAN_TOK_H
#define HEPH_SCAN_TOK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Same numbering as SymKind in hfind.c / hslice.c. */
typedef enum {
    DK_FN = 0, DK_CLASS, DK_STRUCT, DK_TYPE, DK_IFACE, DK_ENUM, DK_TRAIT, DK_CONST, DK_MACRO
} DeclKind;

typedef struct {
    int      start_line; /* first token, decorators and attributes included */
    int      def_line;   /* line holding the name */
    int      end_line;
    DeclKind kind;
    char     name[252];
    char     sig[141];
} Decl;

typedef struct {
    Decl *items;
    int   len, cap;
} DeclVec;

typedef enum { TK_ID = 1, TK_NUM, TK_STR, TK_RE, TK_JSX, TK_P } TokKind;

typedef struct {
    uint32_t off, len;
    int32_t  line;
    int32_t  end_line; /* differs from `line` for multi-line strings, templates and JSX */
    int32_t  match;    /* matching bracket, or -1 */
    uint8_t  kind;
    char     ch;       /* punctuation character; 'A' for `=>`, 'S' for `::`, 'o' for other operators */
    bool     nl;       /* first token on its line */
} Tok;

typedef struct {
    const char *raw;
    size_t      len;
    Tok        *t;
    int         n, cap;
    bool        oom;
} Toks;

static inline bool tok_id_start(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$' || c >= 0x80;
}

static inline bool tok_id_char(unsigned char c) {
    return tok_id_start(c) || (c >= '0' && c <= '9');
}

static inline Tok *tok_push(Toks *ts, TokKind kind, char ch, size_t off, size_t len, int line, int end_line, bool nl) {
    if (ts->n == ts->cap) {
        int nc = ts->cap ? ts->cap * 2 : 4096;
        Tok *g = realloc(ts->t, (size_t)nc * sizeof(Tok));
        if (!g) { ts->oom = true; return NULL; }
        ts->t = g;
        ts->cap = nc;
    }
    Tok *k = &ts->t[ts->n++];
    *k = (Tok){ (uint32_t)off, (uint32_t)len, line, end_line, -1, (uint8_t)kind, ch, nl };
    return k;
}

static inline bool tok_is(const Toks *ts, int i, const char *s) {
    if (i < 0 || i >= ts->n || ts->t[i].kind != TK_ID) return false;
    size_t l = strlen(s);
    return ts->t[i].len == l && memcmp(ts->raw + ts->t[i].off, s, l) == 0;
}

static inline bool tok_in(const Toks *ts, int i, const char *const *list) {
    for (int k = 0; list[k]; k++) if (tok_is(ts, i, list[k])) return true;
    return false;
}

/* Punctuation test; false past the end. */
static inline bool tok_p(const Toks *ts, int i, char ch) {
    return i >= 0 && i < ts->n && ts->t[i].kind == TK_P && ts->t[i].ch == ch;
}

static inline bool tok_id(const Toks *ts, int i) {
    return i >= 0 && i < ts->n && ts->t[i].kind == TK_ID;
}

/* Index just after token i, stepping over a whole bracketed region. */
static inline int tok_next(const Toks *ts, int i) {
    if (i < ts->n && ts->t[i].kind == TK_P && ts->t[i].match > i) return ts->t[i].match + 1;
    return i + 1;
}

/* Copies source text [a, b) with whitespace runs collapsed. */
static inline void decl_sig(const char *raw, size_t a, size_t b, char *out, size_t cap) {
    size_t n = 0;
    bool sp = false;
    for (size_t i = a; i < b && n + 1 < cap; i++) {
        unsigned char c = (unsigned char)raw[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') { sp = n > 0; continue; }
        if (sp) { out[n++] = ' '; sp = false; if (n + 1 >= cap) break; }
        out[n++] = (char)c;
    }
    while (n > 0 && ((unsigned char)out[n - 1] & 0xC0) == 0x80 && n + 4 >= cap) n--; /* no split UTF-8 */
    if (n > 0 && (unsigned char)out[n - 1] >= 0xC0) n--;
    out[n] = '\0';
}

/* Appends a declaration given by byte offsets; `prefix` ("Class") is optional. */
static inline void decl_add(DeclVec *v, const char *raw, size_t len, int start_line, size_t sig_off,
                            size_t name_off, size_t nl, int def_line, int end_line, DeclKind kind, const char *prefix) {
    if (nl < 2 || nl > 210) return;
    if (v->len == v->cap) {
        int nc = v->cap ? v->cap * 2 : 64;
        Decl *g = realloc(v->items, (size_t)nc * sizeof(Decl));
        if (!g) return;
        v->items = g;
        v->cap = nc;
    }
    Decl *d = &v->items[v->len++];
    d->start_line = start_line;
    d->def_line = def_line;
    d->end_line = end_line;
    d->kind = kind;
    size_t pl = prefix ? strlen(prefix) : 0;
    if (pl > 38) pl = 0;
    if (pl) { memcpy(d->name, prefix, pl); d->name[pl++] = '.'; }
    memcpy(d->name + pl, raw + name_off, nl);
    d->name[pl + nl] = '\0';
    /* Signature: from the declaration keyword to the end of the line holding the name. */
    size_t b = name_off + nl;
    while (b < len && raw[b] != '\n') b++;
    decl_sig(raw, sig_off, b, d->sig, sizeof(d->sig));
    if (name_off - sig_off > 90) { /* long template or typedef head: keep the name visible */
        char head[48];
        decl_sig(raw, sig_off, name_off, head, sizeof(head));
        size_t hl = strlen(head);
        memcpy(d->sig, head, hl);
        memcpy(d->sig + hl, " ... ", 5);
        decl_sig(raw, name_off, b, d->sig + hl + 5, sizeof(d->sig) - hl - 5);
    }
}

/* Records tokens first..last named by token `name`. */
static inline void decl_push(DeclVec *v, const Toks *ts, int first, int sig_from, int name, int last,
                             DeclKind kind, const char *prefix) {
    const Tok *nt = &ts->t[name];
    size_t off = nt->off, nl = nt->len;
    if (nl > 1 && ts->raw[off] == '#') { off++; nl--; }
    if (last >= ts->n) last = ts->n - 1;
    if (last < name) last = name;
    decl_add(v, ts->raw, ts->len, ts->t[first].line, ts->t[sig_from].off, off, nl, nt->line,
             ts->t[last].end_line, kind, prefix);
}

/* Bracket pairing shared by the simpler lexers. */
typedef struct { int *st; int sp, cap; } TokStack;

static inline void tok_pair(Toks *ts, TokStack *s) {
    Tok *k = &ts->t[ts->n - 1];
    if (k->ch == '(' || k->ch == '[' || k->ch == '{') {
        if (s->sp == s->cap) {
            int nc = s->cap ? s->cap * 2 : 64;
            int *g = realloc(s->st, (size_t)nc * sizeof(int));
            if (!g) { ts->oom = true; return; }
            s->st = g;
            s->cap = nc;
        }
        s->st[s->sp++] = ts->n - 1;
    } else if (k->ch == ')' || k->ch == ']' || k->ch == '}') {
        char open = k->ch == ')' ? '(' : k->ch == ']' ? '[' : '{';
        int q = s->sp - 1;
        while (q >= 0 && ts->t[s->st[q]].ch != open) q--;
        if (q < 0) return;
        ts->t[s->st[q]].match = ts->n - 1;
        k->match = s->st[q];
        s->sp = q;
    }
}

/* Longest `<...>` followed, in tokens: keeps unbalanced input linear. */
#define TOK_ANGLE_MAX 4096

/* Copies token text into a small buffer; empty when it does not fit. */
static inline void tok_copy(const Toks *ts, int i, char *out, size_t cap) {
    out[0] = '\0';
    if (!tok_id(ts, i) || ts->t[i].len >= cap) return;
    memcpy(out, ts->raw + ts->t[i].off, ts->t[i].len);
    out[ts->t[i].len] = '\0';
}

static inline int decl_cmp(const void *a, const void *b) {
    const Decl *x = a, *y = b;
    if (x->def_line != y->def_line) return x->def_line < y->def_line ? -1 : 1;
    if (x->end_line != y->end_line) return x->end_line > y->end_line ? -1 : 1;
    return strcmp(x->name, y->name);
}

#endif
