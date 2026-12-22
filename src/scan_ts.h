/*
 * scan_ts.h - TypeScript / JavaScript declaration scanner (TSX and JSX included).
 *
 * Reports named function declarations at any depth, and at module or namespace level also classes
 * with their methods, interfaces, type aliases, enums, exported variables and variables holding a
 * function. Overload signatures are skipped. Checked by tests/verify_decls.py against the
 * TypeScript parser.
 */
#ifndef HEPH_SCAN_TS_H
#define HEPH_SCAN_TS_H

#include "scan_tok.h"

typedef struct {
    Toks  *ts;
    size_t p;
    int    line;
    bool   nl;   /* newline seen since the previous token */
    bool   jsx;
    int    depth;
} TsLex;

static inline void ts_ws(TsLex *x) {
    const char *r = x->ts->raw;
    size_t n = x->ts->len;
    while (x->p < n) {
        char c = r[x->p];
        if (c == '\n') { x->line++; x->nl = true; x->p++; }
        else if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v') x->p++;
        else if ((unsigned char)c == 0xEF && x->p + 2 < n && (unsigned char)r[x->p + 1] == 0xBB) x->p += 3;
        else if ((unsigned char)c == 0xC2 && x->p + 1 < n && (unsigned char)r[x->p + 1] == 0xA0) x->p += 2;
        else if (c == '/' && x->p + 1 < n && r[x->p + 1] == '/') {
            while (x->p < n && r[x->p] != '\n') x->p++;
        } else if (c == '/' && x->p + 1 < n && r[x->p + 1] == '*') {
            x->p += 2;
            while (x->p < n && !(r[x->p] == '*' && x->p + 1 < n && r[x->p + 1] == '/')) {
                if (r[x->p] == '\n') { x->line++; x->nl = true; }
                x->p++;
            }
            x->p = x->p + 2 < n ? x->p + 2 : n;
        } else return;
    }
}

static const char *const TS_OPERATOR_KW[] = {
    "return", "typeof", "instanceof", "in", "of", "new", "delete", "void", "throw", "case", "do",
    "else", "await", "yield", "default", "extends", NULL
};

/* True when the next token must start an operand, so `/` opens a regex and `<` opens JSX. */
static inline bool ts_operand_next(const Toks *ts) {
    if (ts->n == 0) return true;
    const Tok *k = &ts->t[ts->n - 1];
    if (k->kind == TK_ID) return tok_in(ts, ts->n - 1, TS_OPERATOR_KW) && !tok_p(ts, ts->n - 2, '.');
    if (k->kind != TK_P) return false;
    if (k->ch == ')') { /* `if (x) /re/` */
        static const char *const HEAD[] = { "if", "while", "for", "with", NULL };
        return k->match > 0 && tok_in(ts, k->match - 1, HEAD) && !tok_p(ts, k->match - 2, '.');
    }
    if (k->ch == 'p' || k->ch == 'N') return false; /* postfix ++, -- and non-null `!` */
    return k->ch != ']' && k->ch != '}';
}

static inline void ts_lex(TsLex *x, bool nested);

/* `...` template from its opening backtick; `${}` holes are tokenized as a balanced group. */
static inline void ts_template(TsLex *x) {
    const char *r = x->ts->raw;
    size_t n = x->ts->len, a = x->p++;
    bool nl = x->nl;
    int line = x->line, slot = x->ts->n;
    tok_push(x->ts, TK_STR, 0, a, 1, line, line, nl);
    x->nl = false;
    while (x->p < n && r[x->p] != '`') {
        if (r[x->p] == '\\' && x->p + 1 < n) { if (r[x->p + 1] == '\n') x->line++; x->p += 2; }
        else if (r[x->p] == '$' && x->p + 1 < n && r[x->p + 1] == '{') { x->p++; ts_lex(x, true); }
        else { if (r[x->p] == '\n') x->line++; x->p++; }
    }
    if (x->p < n) x->p++;
    if (x->ts->oom) return;
    /* A group keeps its inner tokens reachable but skippable: "( ... )" */
    if (x->ts->n > slot + 1) {
        x->ts->t[slot].kind = TK_P;
        x->ts->t[slot].ch = '(';
        x->ts->t[slot].match = x->ts->n;
        tok_push(x->ts, TK_P, ')', x->p - 1, 1, x->line, x->line, false);
        if (!x->ts->oom) x->ts->t[x->ts->n - 1].match = slot;
    } else x->ts->t[slot].end_line = x->line;
    x->nl = false;
}

static inline void ts_quote(TsLex *x) {
    const char *r = x->ts->raw;
    size_t n = x->ts->len;
    char q = r[x->p++];
    while (x->p < n && r[x->p] != q && r[x->p] != '\n') {
        if (r[x->p] == '\\' && x->p + 1 < n) {
            if (r[x->p + 1] == '\n') x->line++;
            else if (r[x->p + 1] == '\r' && x->p + 2 < n && r[x->p + 2] == '\n') { x->line++; x->p++; }
            x->p++;
        }
        x->p++;
    }
    if (x->p < n && r[x->p] == q) x->p++;
    if (x->p > n) x->p = n;
}

/* One JSX element from `<`; attribute and child `{}` holes are tokenized. */
static inline void ts_jsx(TsLex *x) {
    const char *r = x->ts->raw;
    size_t n = x->ts->len;
    if (++x->depth > 200) { x->p = n; return; }
    x->p++;
    bool self = false;
    int angle = 0; /* type arguments: <Foo<Bar> x={1}> */
    for (;;) {
        ts_ws(x);
        if (x->p >= n) { x->depth--; return; }
        char c = r[x->p];
        if (c == '/' && x->p + 1 < n && r[x->p + 1] == '>') { x->p += 2; self = true; break; }
        if (c == '<') { angle++; x->p++; }
        else if (c == '>') { x->p++; if (angle-- == 0) break; }
        else if (c == '"' || c == '\'') { /* attribute strings may span lines and have no escapes */
            x->p++;
            while (x->p < n && r[x->p] != c) { if (r[x->p] == '\n') x->line++; x->p++; }
            if (x->p < n) x->p++;
        } else if (c == '{') ts_lex(x, true);
        else x->p++;
    }
    while (!self && x->p < n) {
        char c = r[x->p];
        if (c == '\n') { x->line++; x->p++; }
        else if (c == '{') ts_lex(x, true);
        else if (c == '<') {
            size_t q = x->p + 1;
            while (q < n && (r[q] == ' ' || r[q] == '\n')) q++;
            if (q < n && r[q] == '/') {
                while (x->p < n && r[x->p] != '>') { if (r[x->p] == '\n') x->line++; x->p++; }
                if (x->p < n) x->p++;
                break;
            }
            ts_jsx(x);
        } else x->p++;
    }
    x->depth--;
}

/* `<` in operand position of a JSX file: element, or type parameters of an arrow function? */
static inline bool ts_is_jsx(const TsLex *x) {
    const char *r = x->ts->raw;
    size_t n = x->ts->len, q = x->p + 1;
    if (!x->jsx || q >= n) return false;
    if (r[q] == '>') return true;
    if (!tok_id_start((unsigned char)r[q])) return false;
    while (q < n && (tok_id_char((unsigned char)r[q]) || r[q] == '.' || r[q] == '-' || r[q] == ':')) q++;
    while (q < n && (r[q] == ' ' || r[q] == '\n' || r[q] == '\r' || r[q] == '\t')) q++;
    if (q < n && r[q] == ',') return false;
    if (q + 8 < n && memcmp(r + q, "extends", 7) == 0 && (r[q + 7] == ' ' || r[q + 7] == '\n')) return false;
    return true;
}

/* Tokenizes to the end of input, or with `nested` one `{...}` group starting at the cursor. */
static inline void ts_lex(TsLex *x, bool nested) {
    Toks *ts = x->ts;
    const char *r = ts->raw;
    size_t n = ts->len;
    if (++x->depth > 200) { x->p = n; return; }
    int *st = NULL, sp = 0, scap = 0;
    while (x->p < n && !ts->oom) {
        ts_ws(x);
        if (x->p >= n) break;
        size_t a = x->p;
        unsigned char c = (unsigned char)r[a];
        bool nl = x->nl || ts->n == 0;
        int line = x->line;
        if (tok_id_start(c) || (c == '#' && a + 1 < n && tok_id_start((unsigned char)r[a + 1])) || c == '\\') {
            x->p++;
            while (x->p < n && (tok_id_char((unsigned char)r[x->p]) || r[x->p] == '\\')) {
                if ((unsigned char)r[x->p] == 0xC2 && x->p + 1 < n && (unsigned char)r[x->p + 1] == 0xA0) break;
                x->p++;
            }
            tok_push(ts, TK_ID, 0, a, x->p - a, line, line, nl);
        } else if ((c >= '0' && c <= '9') || (c == '.' && a + 1 < n && r[a + 1] >= '0' && r[a + 1] <= '9')) {
            while (x->p < n && (tok_id_char((unsigned char)r[x->p]) || r[x->p] == '.' ||
                                ((r[x->p] == '+' || r[x->p] == '-') && (r[x->p - 1] == 'e' || r[x->p - 1] == 'E') &&
                                 !(r[a] == '0' && (r[a + 1] == 'x' || r[a + 1] == 'X'))))) x->p++;
            tok_push(ts, TK_NUM, 0, a, x->p - a, line, line, nl);
        } else if (c == '"' || c == '\'') {
            ts_quote(x);
            tok_push(ts, TK_STR, 0, a, x->p - a, line, x->line, nl);
        } else if (c == '`') {
            ts_template(x);
        } else if (c == '/' && ts_operand_next(ts)) {
            bool cls = false;
            x->p++;
            while (x->p < n && r[x->p] != '\n' && (cls || r[x->p] != '/')) {
                if (r[x->p] == '\\') x->p++;
                else if (r[x->p] == '[') cls = true;
                else if (r[x->p] == ']') cls = false;
                x->p++;
            }
            if (x->p > n) x->p = n;
            if (x->p < n && r[x->p] == '/') x->p++;
            while (x->p < n && tok_id_char((unsigned char)r[x->p])) x->p++;
            tok_push(ts, TK_RE, 0, a, x->p - a, line, line, nl);
        } else if (c == '<' && ts_operand_next(ts) && ts_is_jsx(x)) {
            int slot = ts->n;
            tok_push(ts, TK_P, '(', a, 1, line, line, nl);
            x->nl = false;
            ts_jsx(x);
            tok_push(ts, TK_P, ')', x->p ? x->p - 1 : 0, 1, x->line, x->line, false);
            if (ts->oom) break;
            ts->t[slot].match = ts->n - 1;
            ts->t[ts->n - 1].match = slot;
        } else {
            char ch = (char)c, d = a + 1 < n ? r[a + 1] : '\0';
            size_t l = 1;
            if (c == '=' && d == '>') { ch = 'A'; l = 2; }
            else if (c == '=' && d == '=') { ch = 'o'; l = a + 2 < n && r[a + 2] == '=' ? 3 : 2; }
            else if (c == '!' && d == '=') { ch = 'o'; l = a + 2 < n && r[a + 2] == '=' ? 3 : 2; }
            else if ((c == '+' || c == '-') && d == (char)c) { ch = ts_operand_next(ts) ? 'o' : 'p'; l = 2; }
            else if (c == '!') ch = ts_operand_next(ts) ? '!' : 'N';
            else if (c == '<' && d == '<' && !ts_operand_next(ts)) { /* shift, never `<` + JSX */
                ch = 'o'; l = a + 2 < n && r[a + 2] == '=' ? 3 : 2;
            } else if (c == '<' && d == '=') { ch = 'o'; l = 2; }
            else if (c == '?' && (d == '?' || (d == '.' && !(a + 2 < n && r[a + 2] >= '0' && r[a + 2] <= '9')))) {
                ch = d == '.' ? '.' : 'o'; l = 2;
            } else if ((c == '&' || c == '|') && d == (char)c) { ch = 'o'; l = 2; }
            else if (c == '.' && d == '.') { ch = 'o'; l = 3; }
            else if (strchr("+-*/%^&|", c) && d == '=') { ch = 'o'; l = 2; }
            x->p = a + l < n ? a + l : n;
            Tok *k = tok_push(ts, TK_P, ch, a, l, line, line, nl);
            if (!k) break;
            if (ch == '(' || ch == '[' || ch == '{') {
                if (sp == scap) {
                    int nc = scap ? scap * 2 : 64;
                    int *g = realloc(st, (size_t)nc * sizeof(int));
                    if (!g) { ts->oom = true; break; }
                    st = g;
                    scap = nc;
                }
                st[sp++] = ts->n - 1;
            } else if (ch == ')' || ch == ']' || ch == '}') {
                char open = ch == ')' ? '(' : ch == ']' ? '[' : '{';
                int s = sp - 1;
                while (s >= 0 && ts->t[st[s]].ch != open) s--;
                if (s >= 0) {
                    ts->t[st[s]].match = ts->n - 1;
                    k->match = st[s];
                    sp = s;
                }
                if (nested && sp == 0) break;
            }
        }
        x->nl = false;
    }
    x->nl = false;
    free(st);
    x->depth--;
}

/* Steps over `<...>` starting at i; returns i when it is not balanced. */
static inline int ts_angle(const Toks *ts, int i) {
    int d = 0, left = TOK_ANGLE_MAX;
    for (int k = i; k < ts->n && left-- > 0; k = tok_next(ts, k)) {
        if (tok_p(ts, k, '<')) d++;
        else if (tok_p(ts, k, '>')) { if (--d == 0) return k + 1; }
        else if (tok_p(ts, k, ';') || tok_p(ts, k, ')') || tok_p(ts, k, '}') || tok_p(ts, k, ']')) return i;
    }
    return i;
}

/* `(` opens the parameters of a function type, not a parenthesized type: `(a: T) =>`, `() =>`. */
static inline bool ts_type_params(const Toks *ts, int i) {
    int e = ts->t[i].match;
    if (e < 0 || !tok_p(ts, e + 1, 'A')) return false;
    if (i + 1 == e || tok_p(ts, i + 1, 'o')) return true;
    int k = tok_next(ts, i + 1);
    return k == e || tok_p(ts, k, ':') || tok_p(ts, k, ',') || tok_p(ts, k, '?') || tok_p(ts, k, '=');
}

/* Index after the type expression starting at i. */
static inline int ts_type(const Toks *ts, int i) {
    static const char *const PRE[] = {
        "keyof", "typeof", "readonly", "unique", "infer", "asserts", "new", "abstract", "import", NULL
    };
    int cond = 0;
    for (;;) {
        /* operand */
        while (tok_p(ts, i, '|') || tok_p(ts, i, '&') || tok_p(ts, i, '-') || tok_p(ts, i, 'o')) i++;
        while (tok_in(ts, i, PRE) && i + 1 < ts->n && !ts->t[i + 1].nl &&
               (ts->t[i + 1].kind != TK_P || strchr("({[<", ts->t[i + 1].ch))) i++;
        if (i >= ts->n) return i;
        if (tok_p(ts, i, '<')) { int k = ts_angle(ts, i); if (k == i) return i; i = k; }
        const Tok *k = &ts->t[i];
        if (k->kind == TK_P && !(k->ch == '(' || k->ch == '{' || k->ch == '[')) return i;
        if (k->ch == '(' && k->kind == TK_P && ts_type_params(ts, i)) { i = k->match + 2; continue; }
        i = tok_next(ts, i);
        /* postfix */
        for (;;) {
            if (tok_p(ts, i, '.')) i += 2;
            else if (tok_p(ts, i, '<') && !ts->t[i].nl) { int e = ts_angle(ts, i); if (e == i) break; i = e; }
            else if (tok_p(ts, i, '[') && !ts->t[i].nl) i = tok_next(ts, i);
            else break;
        }
        /* operator */
        if (tok_p(ts, i, '|') || tok_p(ts, i, '&')) { i++; continue; }
        if ((tok_is(ts, i, "extends") || tok_is(ts, i, "is")) && !ts->t[i].nl) { i++; continue; }
        if (tok_is(ts, i, "extends")) { i++; continue; }
        if (tok_p(ts, i, '?')) { cond++; i++; continue; }
        if (tok_p(ts, i, ':') && cond > 0) { cond--; i++; continue; }
        return i;
    }
}

static inline bool ts_ends_operand(const Toks *ts, int i) {
    if (i < 0) return false;
    const Tok *k = &ts->t[i];
    if (k->kind == TK_ID) return !tok_in(ts, i, TS_OPERATOR_KW) || tok_p(ts, i - 1, '.');
    if (k->kind != TK_P) return true;
    return k->ch == ')' || k->ch == ']' || k->ch == '}' || k->ch == 'p' || k->ch == 'N' || k->ch == '>';
}

/* Last token of the statement whose remaining expression starts at i (semicolon included). */
static inline int ts_expr_end(const Toks *ts, int i) {
    static const char *const CONT[] = { "in", "instanceof", "of", NULL };
    int from = i;
    while (i < ts->n) {
        const Tok *k = &ts->t[i];
        if (k->kind == TK_P) {
            if (k->ch == ';') return i;
            if (k->ch == ')' || k->ch == ']' || k->ch == '}') return i - 1;
        }
        if (i > from && k->nl && ts_ends_operand(ts, i - 1)) {
            bool cont;
            if (k->kind == TK_ID) cont = tok_in(ts, i, CONT);
            else if (k->kind == TK_P) {
                cont = !(k->ch == '{' || k->ch == '@' || k->ch == '!' || k->ch == '~' ||
                         (k->ch == 'o' && (ts->raw[k->off] == '+' || ts->raw[k->off] == '-') && ts->raw[k->off + 1] == ts->raw[k->off]) || k->ch == 'p');
                if (k->ch == '{' && tok_p(ts, i - 1, ')')) cont = true;
                if (k->ch == '(' && ts->raw[k->off] == '<') cont = false; /* JSX element */
            } else cont = k->kind == TK_STR && ts->raw[k->off] == '`';
            if (!cont) return i - 1;
        }
        i = tok_next(ts, i);
    }
    return ts->n - 1;
}

/* Body `{` of the function whose parameter list or type parameters start at i; -1 = signature only.
 * `*end` receives the last token either way. */
static inline int ts_fn_body(const Toks *ts, int i, int *end) {
    if (tok_p(ts, i, '<')) i = ts_angle(ts, i);
    if (!tok_p(ts, i, '(') || ts->t[i].match < 0) { *end = i < ts->n ? i : ts->n - 1; return -1; }
    i = ts->t[i].match + 1;
    if (tok_p(ts, i, ':')) i = ts_type(ts, i + 1);
    if (tok_p(ts, i, '{')) {
        *end = ts->t[i].match >= 0 ? ts->t[i].match : ts->n - 1;
        return i;
    }
    *end = tok_p(ts, i, ';') ? i : i - 1;
    return -1;
}

/* A finished function literal that is called or dereferenced is not the value itself. */
static inline bool ts_applied(const Toks *ts, int i) {
    return tok_p(ts, i, '(') || tok_p(ts, i, '.') || tok_p(ts, i, '[');
}

/* Does the expression at i evaluate to a function literal? */
static inline bool ts_fn_expr(const Toks *ts, int i) {
    for (int guard = 0; guard < 8; guard++) {
        if (tok_is(ts, i, "async") && i + 1 < ts->n && !ts->t[i + 1].nl && !tok_p(ts, i + 1, 'A')) i++;
        if (tok_is(ts, i, "function")) {
            int k = i + 1, last = i;
            if (tok_p(ts, k, '*')) k++;
            if (tok_id(ts, k)) k++;
            return ts_fn_body(ts, k, &last) >= 0 && !ts_applied(ts, last + 1);
        }
        if (tok_id(ts, i)) return tok_p(ts, i + 1, 'A');
        if (tok_p(ts, i, '<')) { int e = ts_angle(ts, i); if (e == i) return false; i = e; }
        if (!tok_p(ts, i, '(') || ts->t[i].match < 0) return false;
        int e = ts->t[i].match + 1;
        if (tok_p(ts, e, 'A')) return true;
        if (tok_p(ts, e, ':') && tok_p(ts, ts_type(ts, e + 1), 'A')) return true;
        if (ts_applied(ts, e)) return false;
        i++;
    }
    return false;
}

/* First `{` of a class or interface head starting at i, or -1. */
static inline int ts_head_brace(const Toks *ts, int i) {
    while (i < ts->n) {
        if (tok_p(ts, i, '{')) return i;
        if (tok_p(ts, i, ';') || tok_p(ts, i, '}')) return -1;
        if (tok_p(ts, i, '<')) { int e = ts_angle(ts, i); i = e == i ? i + 1 : e; }
        else i = tok_next(ts, i);
    }
    return -1;
}

static inline int ts_decorators(const Toks *ts, int i) {
    while (tok_p(ts, i, '@')) {
        i++;
        if (tok_p(ts, i, '(')) { i = tok_next(ts, i); continue; }
        while (tok_id(ts, i)) {
            i++;
            if (tok_p(ts, i, '.')) i++;
            else break;
        }
        if (tok_p(ts, i, '<')) i = ts_angle(ts, i);
        if (tok_p(ts, i, '(')) i = tok_next(ts, i);
    }
    return i;
}

static inline void ts_class_body(DeclVec *v, const Toks *ts, int i, int end, const char *cls) {
    static const char *const MODS[] = {
        "public", "private", "protected", "static", "readonly", "override", "abstract", "async",
        "get", "set", "accessor", "declare", NULL
    };
    while (i < end) {
        if (tok_p(ts, i, ';')) { i++; continue; }
        int first = i;
        i = ts_decorators(ts, i);
        int sig = i;
        while (tok_in(ts, i, MODS) && i + 1 < end &&
               !(ts->t[i + 1].kind == TK_P && strchr("(=:;?N<}", ts->t[i + 1].ch))) i++;
        if (tok_p(ts, i, '{')) { i = tok_next(ts, i); continue; } /* static block */
        if (tok_p(ts, i, '*')) i++;
        if (i >= end) return;
        int name = i;
        bool named = tok_id(ts, i);
        i = tok_next(ts, i);
        if (tok_p(ts, i, '?') || tok_p(ts, i, 'N')) i++;
        int last = i - 1;
        if (tok_p(ts, i, '(') || tok_p(ts, i, '<')) {
            int body = ts_fn_body(ts, i, &last);
            if (body >= 0 && named) decl_push(v, ts, first, sig, name, last, DK_FN, cls);
        } else {
            bool fn = false;
            if (tok_p(ts, i, ':')) { i = ts_type(ts, i + 1); last = i - 1; }
            if (tok_p(ts, i, '=')) {
                fn = ts_fn_expr(ts, i + 1);
                last = ts_expr_end(ts, i + 1);
            } else if (tok_p(ts, i, ';')) last = i;
            if (fn && named) decl_push(v, ts, first, sig, name, last, DK_FN, cls);
        }
        i = last + 1 > first ? last + 1 : first + 1;
    }
}

/* Statements at module or namespace level. */
static inline void ts_scope(DeclVec *v, const Toks *ts, int i, int end, int nest) {
    static const char *const MODS[] = { "export", "default", "declare", "abstract", "async", NULL };
    if (nest > 64) return;
    while (i < end) {
        int first = i;
        i = ts_decorators(ts, i);
        int sig = i;
        bool exported = false;
        while (tok_in(ts, i, MODS) && i + 1 < end &&
               !(ts->t[i + 1].kind == TK_P && strchr("(=:.;,A", ts->t[i + 1].ch))) {
            if (tok_is(ts, i, "export")) exported = true;
            i++;
            i = ts_decorators(ts, i);
        }
        if (i >= end) return;
        int last = -1;
        bool word = tok_id(ts, i + 1) && !ts->t[i + 1].nl;
        if (tok_is(ts, i, "function")) {
            int k = i + 1;
            if (tok_p(ts, k, '*')) k++;
            if (tok_id(ts, k)) k++;
            (void)ts_fn_body(ts, k, &last); /* reported by the depth-independent pass */
        } else if (tok_is(ts, i, "class") && (tok_id(ts, i + 1) || tok_p(ts, i + 1, '{'))) {
            int b = ts_head_brace(ts, i + 1);
            if (b >= 0) {
                last = ts->t[b].match >= 0 ? ts->t[b].match : end - 1;
                char cls[64] = "";
                if (tok_id(ts, i + 1) && !tok_is(ts, i + 1, "extends")) {
                    decl_push(v, ts, first, sig, i + 1, last, DK_CLASS, NULL);
                    if (ts->t[i + 1].len < sizeof(cls)) {
                        memcpy(cls, ts->raw + ts->t[i + 1].off, ts->t[i + 1].len);
                        cls[ts->t[i + 1].len] = '\0';
                    }
                }
                ts_class_body(v, ts, b + 1, last, cls[0] ? cls : NULL);
            }
        } else if (tok_is(ts, i, "interface") && word) {
            int b = ts_head_brace(ts, i + 2);
            if (b >= 0) {
                last = ts->t[b].match >= 0 ? ts->t[b].match : end - 1;
                decl_push(v, ts, first, sig, i + 1, last, DK_IFACE, NULL);
            }
        } else if (tok_is(ts, i, "type") && word) {
            int k = i + 2;
            if (tok_p(ts, k, '<')) k = ts_angle(ts, k);
            if (tok_p(ts, k, '=')) {
                k = ts_type(ts, k + 1);
                last = tok_p(ts, k, ';') ? k : k - 1;
                decl_push(v, ts, first, sig, i + 1, last, DK_TYPE, NULL);
            }
        } else if ((tok_is(ts, i, "enum") && word) || (tok_is(ts, i, "const") && tok_is(ts, i + 1, "enum"))) {
            int nm = tok_is(ts, i, "enum") ? i + 1 : i + 2;
            if (tok_id(ts, nm) && tok_p(ts, nm + 1, '{')) {
                last = ts->t[nm + 1].match >= 0 ? ts->t[nm + 1].match : end - 1;
                decl_push(v, ts, first, sig, nm, last, DK_ENUM, NULL);
            }
        } else if (((tok_is(ts, i, "namespace") || tok_is(ts, i, "module")) &&
                    (word || (i + 1 < end && ts->t[i + 1].kind == TK_STR && !ts->t[i + 1].nl))) ||
                   (tok_is(ts, i, "global") && tok_p(ts, i + 1, '{'))) {
            int k = i + 1;
            while (k < end && (tok_id(ts, k) || tok_p(ts, k, '.') || ts->t[k].kind == TK_STR)) k++;
            if (tok_p(ts, k, '{')) {
                last = ts->t[k].match >= 0 ? ts->t[k].match : end;
                ts_scope(v, ts, k + 1, last, nest + 1);
            }
        } else if (tok_is(ts, i, "const") || tok_is(ts, i, "let") || tok_is(ts, i, "var")) {
            int nm = i + 1, k = tok_next(ts, nm);
            bool named = tok_id(ts, nm);
            if (tok_p(ts, k, 'N')) k++;
            if (tok_p(ts, k, ':')) k = ts_type(ts, k + 1);
            bool fn = false;
            if (tok_p(ts, k, '=')) { fn = ts_fn_expr(ts, k + 1); last = ts_expr_end(ts, k + 1); }
            else if (tok_p(ts, k, ',') || tok_is(ts, k, "of") || tok_is(ts, k, "in")) last = ts_expr_end(ts, k);
            else last = tok_p(ts, k, ';') ? k : k - 1;
            if (named && (fn || exported)) decl_push(v, ts, first, sig, nm, last, fn ? DK_FN : DK_CONST, NULL);
        }
        if (last >= i) { i = last + 1; continue; }
        /* Any other statement: step over it token by token, brackets whole. */
        if (tok_p(ts, i, '{')) { i = tok_next(ts, i); continue; }
        int e = ts_expr_end(ts, i);
        i = e + 1 > i ? e + 1 : i + 1;
    }
}

/* Named function declarations wherever a statement can start, and named function expressions passed
 * as an argument: `memo(function Row() {})`. */
static inline void ts_functions(DeclVec *v, const Toks *ts) {
    static const char *const MODS[] = { "async", "default", "export", "declare", NULL };
    for (int i = 0; i + 1 < ts->n; i++) {
        if (!tok_is(ts, i, "function")) continue;
        int nm = i + 1;
        if (tok_p(ts, nm, '*')) nm++;
        if (!tok_id(ts, nm) || !(tok_p(ts, nm + 1, '(') || tok_p(ts, nm + 1, '<'))) continue;
        int first = i;
        bool exported = false, ambient = false;
        while (tok_in(ts, first - 1, MODS) && !tok_p(ts, first - 2, '.')) {
            first--;
            if (tok_is(ts, first, "export")) exported = true;
            if (tok_is(ts, first, "declare")) ambient = true;
        }
        const int b = first - 1;
        bool arg = tok_p(ts, b, ',') || (tok_p(ts, b, '(') && ts->raw[ts->t[b].off] == '(' &&
                                         (ts_ends_operand(ts, b - 1) && !tok_p(ts, b - 1, 'N')));
        if (arg && tok_p(ts, b, ',')) { /* a call argument, not an array element or object member */
            int q = b;
            while (q >= 0 && !(ts->t[q].kind == TK_P && strchr("([{", ts->t[q].ch)))
                q = ts->t[q].kind == TK_P && ts->t[q].match >= 0 && ts->t[q].match < q ? ts->t[q].match - 1 : q - 1;
            arg = tok_p(ts, q, '(') && ts->raw[ts->t[q].off] == '(' && ts_ends_operand(ts, q - 1);
        }
        bool stmt = arg || b < 0 || exported || tok_p(ts, b, ';') || tok_p(ts, b, '}') || tok_p(ts, b, '{') ||
                    (tok_p(ts, b, ')') && !ts->t[first].nl && ts->raw[ts->t[b].off] == ')') || tok_p(ts, b, ':') ||
                    (ts->t[first].nl && ts_ends_operand(ts, b)) || tok_is(ts, b, "else");
        if (!stmt) continue;
        if (tok_p(ts, b, ':') && !ts->t[first].nl) continue; /* `key: function name() {}` */
        if (tok_p(ts, b, ':')) { /* `case x:` / `label:` start statements, object keys do not */
            int q = b - 1;
            while (q >= 0 && !tok_p(ts, q, ';') && !tok_p(ts, q, '{') && !tok_p(ts, q, '}') &&
                   !tok_p(ts, q, ',') && !tok_is(ts, q, "case") && !tok_is(ts, q, "default")) q--;
            if (!tok_is(ts, q, "case") && !tok_is(ts, q, "default")) continue;
        }
        int last = i, body = ts_fn_body(ts, nm + 1, &last);
        if (body < 0) {
            /* An overload is followed by another signature of the same function. */
            int k = last + 1;
            while (tok_in(ts, k, MODS)) k++;
            if (tok_is(ts, k, "function") && tok_p(ts, k + 1, '*')) k++;
            if (!ambient && k > last && tok_id(ts, k + 1) && (tok_is(ts, k, "function") || tok_p(ts, k, '*')) &&
                ts->t[k + 1].len == ts->t[nm].len &&
                memcmp(ts->raw + ts->t[k + 1].off, ts->raw + ts->t[nm].off, ts->t[nm].len) == 0) continue;
        }
        decl_push(v, ts, first, first, nm, last, DK_FN, NULL);
    }
}

/* `jsx`: the file may contain JSX (.tsx, .jsx, .js, .mjs, .cjs). */
static inline void scan_ts(const char *raw, size_t len, bool jsx, DeclVec *out) {
    if (len > UINT32_MAX / 2) return;
    Toks ts = { raw, len, NULL, 0, 0, false };
    TsLex x = { &ts, 0, 1, true, jsx, 0 };
    if (len > 1 && raw[0] == '#' && raw[1] == '!') while (x.p < len && raw[x.p] != '\n') x.p++;
    ts_lex(&x, false);
    if (!ts.oom && ts.n > 0) {
        ts_scope(out, &ts, 0, ts.n, 0);
        ts_functions(out, &ts);
        if (out->len > 1) qsort(out->items, (size_t)out->len, sizeof(Decl), decl_cmp);
    }
    free(ts.t);
}

#endif
