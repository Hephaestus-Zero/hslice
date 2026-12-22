/*
 * scan_sh.h - shell function scanner for sh, bash and zsh.
 *
 * Follows quoting, `$(...)`, here-documents and `case` patterns, so braces and parentheses count only
 * where the shell reads them as syntax. Checked against bash's own parser.
 */
#ifndef HEPH_SCAN_SH_H
#define HEPH_SCAN_SH_H

#include "scan_tok.h"

typedef struct { size_t off, len, sig; int line; } ShFn; /* len 0: none */
typedef struct { char type; ShFn fn; } ShFrame;          /* type: { ( c(ase) i(f) d(o loop) */
typedef struct { size_t off, len; bool dash; } ShDoc;

typedef struct {
    const char *r;
    size_t n, p;
    int line, depth;
    ShDoc docs[8];
    int ndocs;
    bool unclosed; /* a `((` ran to the end of input: later ones are subshells */
    DeclVec *v;
} ShLex;

static inline void sh_list(ShLex *x, char close);

/* Balanced region that is not a command list: arithmetic, extended globs. Cursor on the opener. */
static inline void sh_balanced(ShLex *x, char open, char close) {
    int d = 0;
    while (x->p < x->n) {
        char c = x->r[x->p];
        if (c == '\n') x->line++;
        if (c == '\\' && x->p + 1 < x->n) { if (x->r[x->p + 1] == '\n') x->line++; x->p += 2; continue; }
        x->p++;
        if (c == open) d++;
        else if (c == close && --d == 0) return;
    }
}

static inline void sh_quote(ShLex *x);

/* `$...` expansion; cursor on `$`. */
static inline void sh_dollar(ShLex *x, bool quoted) {
    const char *r = x->r;
    size_t n = x->n;
    char d = x->p + 1 < n ? r[x->p + 1] : '\0';
    if (++x->depth > 100) { x->p = n; return; }
    if (d == '(' && x->p + 2 < n && r[x->p + 2] == '(' && !x->unclosed) {
        /* `$((` is arithmetic when the matching text closes with `))` */
        ShLex save = *x;
        x->p++;
        sh_balanced(x, '(', ')');
        if (!(x->p >= 2 && r[x->p - 1] == ')' && r[x->p - 2] == ')')) { save.unclosed = x->p >= n; *x = save; x->p += 2; sh_list(x, ')'); }
    } else if (d == '(') { x->p += 2; sh_list(x, ')'); }
    else if (d == '{') {
        x->p += 2;
        while (x->p < n && r[x->p] != '}') {
            char c = r[x->p];
            if (c == '\\' && x->p + 1 < n) { if (r[x->p + 1] == '\n') x->line++; x->p += 2; }
            else if (c == '\'' && !quoted) { x->p++; while (x->p < n && r[x->p] != '\'') { if (r[x->p] == '\n') x->line++; x->p++; } if (x->p < n) x->p++; }
            else if (c == '"') sh_quote(x);
            else if (c == '$') sh_dollar(x, quoted);
            else { if (c == '\n') x->line++; x->p++; }
        }
        if (x->p < n) x->p++;
    } else if (d == '\'' && !quoted) {
        x->p += 2;
        while (x->p < n && r[x->p] != '\'') { if (r[x->p] == '\\' && x->p + 1 < n) x->p++; if (r[x->p] == '\n') x->line++; x->p++; }
        if (x->p < n) x->p++;
    } else {
        x->p++;
        if (x->p < n && (d == '#' || d == '$' || d == '?' || d == '!')) x->p++;
    }
    if (x->p > n) x->p = n;
    x->depth--;
}

/* "..." or `...`; cursor on the opening mark. */
static inline void sh_quote(ShLex *x) {
    char q = x->r[x->p++];
    while (x->p < x->n && x->r[x->p] != q) {
        char c = x->r[x->p];
        if (c == '\\' && x->p + 1 < x->n) { if (x->r[x->p + 1] == '\n') x->line++; x->p += 2; }
        else if (c == '$' && q == '"') sh_dollar(x, true);
        else if (c == '`' && q == '"') sh_quote(x);
        else { if (c == '\n') x->line++; x->p++; }
    }
    if (x->p < x->n) x->p++;
    else x->p = x->n;
}

/* One word; `=(...)` array values and extended globs belong to it. */
static inline void sh_word(ShLex *x) {
    const char *r = x->r;
    size_t n = x->n, a = x->p;
    while (x->p < n) {
        char c = r[x->p];
        if (c == '\\') { if (x->p + 1 < n && r[x->p + 1] == '\n') x->line++; x->p = x->p + 2 < n ? x->p + 2 : n; }
        else if (c == '\'') { x->p++; while (x->p < n && r[x->p] != '\'') { if (r[x->p] == '\n') x->line++; x->p++; } if (x->p < n) x->p++; }
        else if (c == '"' || c == '`') sh_quote(x);
        else if (c == '$') sh_dollar(x, false);
        else if (c == '(' && x->p > a && r[x->p - 1] == '=') { /* array value: words and comments */
            x->p++;
            if (++x->depth > 100) { x->p = n; return; }
            while (x->p < n && r[x->p] != ')') {
                char w = r[x->p];
                if (w == '\n') { x->line++; x->p++; }
                else if (w == '#') { while (x->p < n && r[x->p] != '\n') x->p++; }
                else if (strchr(" \t\r;&|<>(", w)) x->p++;
                else sh_word(x);
            }
            x->depth--;
            if (x->p < n) x->p++;
        } else if (c == '(' && x->p > a && strchr("@?*+!", r[x->p - 1])) sh_balanced(x, '(', ')');
        else if (strchr(" \t\r\n;&|<>()", c)) break;
        else x->p++;
    }
}

static inline bool sh_is(const ShLex *x, size_t a, const char *w) {
    size_t l = strlen(w);
    return x->p - a == l && memcmp(x->r + a, w, l) == 0;
}

/* Bodies of the here-documents announced on the line that just ended. */
static inline void sh_heredocs(ShLex *x) {
    for (int i = 0; i < x->ndocs; i++) {
        char end[128];
        size_t el = 0;
        for (size_t k = 0; k < x->docs[i].len && el + 1 < sizeof(end); k++) {
            char c = x->r[x->docs[i].off + k];
            if (c != '\'' && c != '"' && c != '\\') end[el++] = c;
        }
        while (x->p < x->n) {
            size_t a = x->p, e = a;
            while (e < x->n && x->r[e] != '\n') e++;
            x->p = e < x->n ? e + 1 : e;
            if (e < x->n) x->line++;
            if (x->docs[i].dash) while (a < e && x->r[a] == '\t') a++;
            if (e > a && x->r[e - 1] == '\r') e--;
            if (e - a == el && memcmp(x->r + a, end, el) == 0) break;
        }
    }
    x->ndocs = 0;
}

/* Commands up to the unquoted `close` (or the end of input when close is 0). */
static inline void sh_list(ShLex *x, char close) {
    const char *r = x->r;
    size_t n = x->n;
    ShFrame *st = NULL;
    int sp = 0, cap = 0;
    ShFn pend = {0}; /* function header seen, body expected */
    bool cmd = true, pat = false; /* command position; inside a case pattern list */
    bool closed = false;          /* right after `fi`, `done`, `esac`, `}` or `)`: closers may follow directly */
    if (++x->depth > 100) { x->p = n; return; }
#define SH_PUSH(T) do { \
        if (sp == cap) { \
            int nc = cap ? cap * 2 : 16; \
            ShFrame *g = realloc(st, (size_t)nc * sizeof(ShFrame)); \
            if (!g) { x->p = n; goto out; } \
            st = g; cap = nc; \
        } \
        st[sp++] = (ShFrame){ T, pend }; \
        pend.len = 0; \
    } while (0)
#define SH_POP(T) do { \
        if (sp > 0 && st[sp - 1].type == (T)) { \
            ShFn *f = &st[--sp].fn; \
            if (f->len) decl_add(x->v, r, n, f->line, f->sig, f->off, f->len, f->line, x->line, DK_FN, NULL); \
        } \
    } while (0)
    while (x->p < n) {
        char c = r[x->p];
        if (c == '\n') { x->line++; x->p++; if (x->ndocs) sh_heredocs(x); cmd = !pat; closed = false; continue; }
        if (c == ' ' || c == '\t' || c == '\r') { x->p++; continue; }
        if (c == '\\' && x->p + 1 < n && r[x->p + 1] == '\n') { x->line++; x->p += 2; continue; }
        if (c == '#') { while (x->p < n && r[x->p] != '\n') x->p++; continue; }
        if (c == ')') {
            x->p++;
            if (pat) { pat = false; cmd = true; continue; }
            if (sp > 0 && st[sp - 1].type == '(') { SH_POP('('); cmd = false; closed = true; continue; }
            if (close == ')') goto out;
            continue;
        }
        if (c == '(') {
            if (pat) { x->p++; continue; }
            if (cmd && x->p + 1 < n && r[x->p + 1] == '(' && !x->unclosed) { /* (( arithmetic )) */
                ShLex save = *x;
                sh_balanced(x, '(', ')');
                if (r[x->p - 1] == ')' && r[x->p - 2] == ')') { cmd = false; pend.len = 0; continue; }
                save.unclosed = x->p >= n;
                *x = save;
            }
            x->p++;
            SH_PUSH('(');
            cmd = true;
            continue;
        }
        if (c == ';' || c == '&' || c == '|') {
            bool dsemi = c == ';' && x->p + 1 < n && (r[x->p + 1] == ';' || r[x->p + 1] == '&');
            x->p++;
            if (dsemi) { x->p++; if (x->p < n && r[x->p] == '&') x->p++; }
            if (dsemi && sp > 0 && st[sp - 1].type == 'c') { pat = true; cmd = false; }
            else if (!pat) cmd = true;
            continue;
        }
        if (c == '<' || c == '>') {
            if (x->p + 1 < n && r[x->p + 1] == '(') { x->p += 2; sh_list(x, ')'); continue; } /* process substitution */
            if (c == '<' && x->p + 2 < n && r[x->p + 1] == '<' && r[x->p + 2] == '<') x->p += 3; /* here-string */
            else if (c == '<' && x->p + 1 < n && r[x->p + 1] == '<') {
                x->p += 2;
                bool dash = x->p < n && r[x->p] == '-';
                if (dash) x->p++;
                while (x->p < n && (r[x->p] == ' ' || r[x->p] == '\t')) x->p++;
                size_t a = x->p;
                sh_word(x);
                if (x->ndocs < 8 && x->p > a) x->docs[x->ndocs++] = (ShDoc){ a, x->p - a, dash };
                continue;
            } else x->p += x->p + 1 < n && (r[x->p + 1] == '&' || r[x->p + 1] == '>' || r[x->p + 1] == '|') ? 2 : 1;
            while (x->p < n && (r[x->p] == ' ' || r[x->p] == '\t')) x->p++;
            if (x->p < n && !strchr("\n;&|<>()", r[x->p])) sh_word(x); /* the target is never a command */
            continue;
        }
        size_t a = x->p;
        int line = x->line;
        sh_word(x);
        if (x->p == a) { x->p++; continue; }
        if (pat) { if (sh_is(x, a, "esac")) { pat = false; SH_POP('c'); cmd = false; closed = true; } continue; }
        if (!cmd) {
            static const char *const CLOSER[] = { "}", "fi", "done", "esac", "then", "do", "else", "elif", NULL };
            bool c2 = false;
            for (int k = 0; closed && CLOSER[k]; k++) c2 |= sh_is(x, a, CLOSER[k]);
            closed = false;
            if (!c2) continue;
        }
        closed = false;
        if (sh_is(x, a, "[[")) { /* conditional: operators inside are not syntax */
            while (x->p < n) {
                while (x->p < n && strchr(" \t\r\n;&|<>()#", r[x->p])) { if (r[x->p] == '\n') x->line++; x->p++; }
                size_t w = x->p;
                sh_word(x);
                if (sh_is(x, w, "]]") || x->p == w) break;
            }
            cmd = false;
            pend.len = 0;
            continue;
        }
        if (sh_is(x, a, "{")) { SH_PUSH('{'); continue; }
        if (sh_is(x, a, "}")) { SH_POP('{'); cmd = false; closed = true; continue; }
        if (sh_is(x, a, "if")) { SH_PUSH('i'); continue; }
        if (sh_is(x, a, "fi")) { SH_POP('i'); cmd = false; closed = true; continue; }
        if (sh_is(x, a, "while") || sh_is(x, a, "until")) { SH_PUSH('d'); continue; }
        if (sh_is(x, a, "for") || sh_is(x, a, "select")) {
            SH_PUSH('d');
            while (x->p < n && (r[x->p] == ' ' || r[x->p] == '\t')) x->p++;
            if (x->p < n && r[x->p] == '(') { sh_balanced(x, '(', ')'); cmd = true; }
            else cmd = false;
            continue;
        }
        if (sh_is(x, a, "done")) { SH_POP('d'); cmd = false; closed = true; continue; }
        if (sh_is(x, a, "case")) {
            SH_PUSH('c');
            for (int w = 0; w < 2 && x->p < n; w++) { /* subject, then `in` */
                while (x->p < n && strchr(" \t\r\n", r[x->p])) { if (r[x->p] == '\n') x->line++; x->p++; }
                size_t s0 = x->p;
                sh_word(x);
                if (x->p == s0) break;
            }
            pat = true;
            cmd = false;
            continue;
        }
        if (sh_is(x, a, "esac")) { SH_POP('c'); cmd = false; closed = true; continue; }
        if (sh_is(x, a, "then") || sh_is(x, a, "do") || sh_is(x, a, "else") || sh_is(x, a, "elif") ||
            sh_is(x, a, "!") || sh_is(x, a, "time")) continue;
        /* function header? */
        size_t sig = a, nl = x->p - a;
        size_t q = x->p;
        bool kw = sh_is(x, a, "function");
        while (q < n && (r[q] == ' ' || r[q] == '\t')) q++;
        if (kw && q < n && r[q] != '(' && r[q] != '\n') {
            x->p = a = q;
            sh_word(x);
            nl = x->p - a;
            q = x->p;
            while (q < n && (r[q] == ' ' || r[q] == '\t')) q++;
        } else kw = false;
        size_t z = q;
        if (z < n && r[z] == '(') {
            z++;
            while (z < n && (r[z] == ' ' || r[z] == '\t')) z++;
            z = z < n && r[z] == ')' ? z + 1 : 0;
        } else z = 0;
        pend.len = 0;
        if ((kw || z) && nl > 0 && !memchr(r + a, '=', nl) && !memchr(r + a, '$', nl) && !memchr(r + a, '"', nl)) {
            pend = (ShFn){ a, nl, sig, line };
            if (z) x->p = z;
            continue; /* still command position: the body follows */
        }
        /* `VAR=value cmd` keeps command position */
        const char *eq = memchr(r + a, '=', nl);
        cmd = eq && eq > r + a && tok_id_start((unsigned char)r[a]) && !(eq[-1] == '!');
    }
out:
    free(st);
    x->depth--;
#undef SH_PUSH
#undef SH_POP
}

static inline void scan_sh(const char *raw, size_t len, DeclVec *out) {
    ShLex x = { .r = raw, .n = len, .p = 0, .line = 1, .v = out };
    while (x.p < len) sh_list(&x, 0);
    if (out->len > 1) qsort(out->items, (size_t)out->len, sizeof(Decl), decl_cmp);
}

#endif
