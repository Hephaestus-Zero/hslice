/*
 * scan_c.h - C / C++ declaration scanner.
 *
 * Reports function definitions, named struct/union/enum/class definitions, typedefs, namespaces and
 * function-like macros at file, namespace, `extern "C"` and C++ class level. Works without a
 * preprocessor: every branch of an #if is read, and brackets opened in one branch are paired as if
 * the other branches were absent. Checked by tests/verify_decls.py against libclang.
 */
#ifndef HEPH_SCAN_C_H
#define HEPH_SCAN_C_H

#include "scan_tok.h"

#define C_MAX_BR 256
#define C_MAX_IF 32

typedef struct {
    int st[C_MAX_BR];
    int sp;
} CStack;

static inline void c_emit_macro(DeclVec *v, const char *raw, size_t a, size_t name, size_t nl, int line, int end) {
    Toks one = { raw, 0, NULL, 0, 0, false };
    size_t b = name + nl;
    while (raw[b] && raw[b] != '\n') b++;
    one.len = b;
    Tok k[2] = { { (uint32_t)a, 1, line, line, -1, TK_P, '#', true },
                 { (uint32_t)name, (uint32_t)nl, line, end, -1, TK_ID, 0, false } };
    one.t = k;
    one.n = 2;
    decl_push(v, &one, 0, 0, 1, 1, DK_MACRO, NULL);
}

static inline void c_lex(Toks *ts, DeclVec *v) {
    const char *r = ts->raw;
    size_t n = ts->len, p = 0;
    int line = 1;
    bool nl = true;
    CStack *s = calloc(1, sizeof(CStack));
    CStack *save = calloc(C_MAX_IF, sizeof(CStack)); /* bracket stack at each open #if */
    CStack *alt = calloc(C_MAX_IF, sizeof(CStack));  /* stack left by the first branch */
    bool has_alt[C_MAX_IF] = { false };
    int ifs = 0;
    if (!s || !save || !alt) { ts->oom = true; goto done; }
    while (p < n && !ts->oom) {
        unsigned char c = (unsigned char)r[p];
        if (c == '\n') { line++; nl = true; p++; continue; }
        if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v') { p++; continue; }
        if (c == '\\' && p + 1 < n && (r[p + 1] == '\n' || r[p + 1] == '\r')) { p++; continue; }
        if (c == '/' && p + 1 < n && r[p + 1] == '/') {
            while (p < n && r[p] != '\n') {
                if (r[p] == '\\' && p + 1 < n && r[p + 1] == '\n') { line++; p++; }
                p++;
            }
            continue;
        }
        if (c == '/' && p + 1 < n && r[p + 1] == '*') {
            p += 2;
            while (p < n && !(r[p] == '*' && p + 1 < n && r[p + 1] == '/')) { if (r[p] == '\n') line++; p++; }
            p = p + 2 < n ? p + 2 : n;
            continue;
        }
        if (c == '#' && nl) {
            size_t a = p++, w;
            int l0 = line;
            while (p < n && (r[p] == ' ' || r[p] == '\t')) p++;
            w = p;
            while (p < n && tok_id_char((unsigned char)r[p])) p++;
            size_t wl = p - w;
            size_t nm = 0, nn = 0;
            if (wl == 6 && memcmp(r + w, "define", 6) == 0) {
                while (p < n && (r[p] == ' ' || r[p] == '\t')) p++;
                nm = p;
                while (p < n && tok_id_char((unsigned char)r[p])) p++;
                nn = (p < n && r[p] == '(') ? p - nm : 0;
            }
            /* rest of the directive: continuations, comments, strings */
            while (p < n && r[p] != '\n') {
                if (r[p] == '\\' && p + 1 < n && r[p + 1] == '\n') { line++; p += 2; continue; }
                if (r[p] == '\\' && p + 2 < n && r[p + 1] == '\r' && r[p + 2] == '\n') { line++; p += 3; continue; }
                if (r[p] == '/' && p + 1 < n && r[p + 1] == '/') {
                    while (p < n && r[p] != '\n') p++;
                    break;
                }
                if (r[p] == '/' && p + 1 < n && r[p + 1] == '*') {
                    p += 2;
                    while (p < n && !(r[p] == '*' && p + 1 < n && r[p + 1] == '/')) { if (r[p] == '\n') line++; p++; }
                    p = p + 2 < n ? p + 2 : n;
                    continue;
                }
                if (r[p] == '\'' && p + 2 < n) { /* '"' does not open a string */
                    if (r[p + 1] == '\\' && p + 3 < n && r[p + 3] == '\'') { p += 4; continue; }
                    if (r[p + 2] == '\'') { p += 3; continue; }
                }
                if (r[p] == '"' && wl == 6) {
                    p++;
                    while (p < n && r[p] != '"' && r[p] != '\n') p += (r[p] == '\\' && p + 1 < n && r[p + 1] != '\n') ? 2 : 1;
                    if (p < n && r[p] == '"') p++;
                    continue;
                }
                p++;
            }
            if (p > n) p = n;
            if (nn > 2) {
                size_t z = p; /* a trailing `\` may continue onto blank lines */
                int zl = line;
                while (z > nm && (r[z - 1] == '\n' || r[z - 1] == ' ' || r[z - 1] == '\t' || r[z - 1] == '\r' ||
                                  (r[z - 1] == '\\' && zl < line))) if (r[--z] == '\n') zl--;
                c_emit_macro(v, r, a, nm, nn, l0, zl);
            }
            if (wl >= 2 && memcmp(r + w, "if", 2) == 0) {
                if (ifs < C_MAX_IF) { save[ifs] = *s; has_alt[ifs] = false; }
                ifs++;
            } else if (wl >= 4 && memcmp(r + w, "el", 2) == 0 && ifs > 0) {
                if (ifs <= C_MAX_IF) {
                    if (!has_alt[ifs - 1]) { alt[ifs - 1] = *s; has_alt[ifs - 1] = true; }
                    *s = save[ifs - 1];
                }
            } else if (wl == 5 && memcmp(r + w, "endif", 5) == 0 && ifs > 0) {
                ifs--;
                /* Openers left by the first branch close where the last branch's openers do. */
                if (ifs < C_MAX_IF && has_alt[ifs]) {
                    CStack *o = &alt[ifs];
                    for (int k = save[ifs].sp; k < o->sp && k < s->sp; k++)
                        ts->t[o->st[k]].match = -2 - s->st[k];
                    if (o->sp > s->sp) *s = *o;
                }
            }
            continue;
        }
        size_t a = p;
        bool first = nl;
        nl = false;
        if (c == '"' || c == '\'') {
            int l0 = line;
            bool rawstr = c == '"' && a > 0 && r[a - 1] == 'R' && ts->n > 0 &&
                          ts->t[ts->n - 1].kind == TK_ID && ts->t[ts->n - 1].off + ts->t[ts->n - 1].len == a;
            p++;
            if (rawstr) {
                size_t d = p;
                while (p < n && r[p] != '(' && p - d < 17) p++;
                size_t dl = p - d;
                while (p < n && !(r[p] == ')' && p + dl + 1 < n && memcmp(r + p + 1, r + d, dl) == 0 && r[p + dl + 1] == '"')) {
                    if (r[p] == '\n') line++;
                    p++;
                }
                p = p + dl + 2 < n ? p + dl + 2 : n;
            } else {
                while (p < n && (unsigned char)r[p] != c && r[p] != '\n') {
                    if (r[p] == '\\' && p + 1 < n) { p++; if (r[p] == '\n') line++; }
                    p++;
                }
                if (p < n && (unsigned char)r[p] == c) p++;
                if (p > n) p = n;
            }
            tok_push(ts, TK_STR, 0, a, p - a, l0, line, first);
        } else if (tok_id_start(c)) {
            while (p < n && tok_id_char((unsigned char)r[p])) p++;
            tok_push(ts, TK_ID, 0, a, p - a, line, line, first);
        } else if ((c >= '0' && c <= '9') || (c == '.' && p + 1 < n && r[p + 1] >= '0' && r[p + 1] <= '9')) {
            while (p < n && (tok_id_char((unsigned char)r[p]) || r[p] == '.' ||
                             (r[p] == '\'' && p + 1 < n && tok_id_char((unsigned char)r[p + 1])) ||
                             ((r[p] == '+' || r[p] == '-') && strchr("eEpP", r[p - 1]) && p > a))) p++;
            tok_push(ts, TK_NUM, 0, a, p - a, line, line, first);
        } else {
            char ch = (char)c, d = p + 1 < n ? r[p + 1] : '\0';
            size_t l = 1;
            if (c == ':' && d == ':') { ch = 'S'; l = 2; }
            else if (c == '=' && d == '=') { ch = 'o'; l = 2; }
            else if (strchr("!<>+-*/%^&|", c) && d == '=') { ch = 'o'; l = 2; }
            else if (c == '-' && d == '>') { ch = 'A'; l = 2; }
            p += l;
            Tok *k = tok_push(ts, TK_P, ch, a, l, line, line, first);
            if (!k) break;
            if (ch == '(' || ch == '[' || ch == '{') {
                if (s->sp < C_MAX_BR) s->st[s->sp++] = ts->n - 1;
            } else if (ch == ')' || ch == ']' || ch == '}') {
                char open = ch == ')' ? '(' : ch == ']' ? '[' : '{';
                int q = s->sp - 1;
                while (q >= 0 && ts->t[s->st[q]].ch != open) q--;
                if (q >= 0) {
                    ts->t[s->st[q]].match = ts->n - 1;
                    k->match = s->st[q];
                    s->sp = q;
                }
            }
        }
    }
    for (int i = ts->n - 1; i >= 0; i--) {
        int m = ts->t[i].match;
        if (m <= -2) ts->t[i].match = (-2 - m) < ts->n && ts->t[-2 - m].match > i ? ts->t[-2 - m].match : -1;
    }
done:
    free(s);
    free(save);
    free(alt);
}

static inline int c_close(const Toks *ts, int i, int end) {
    return ts->t[i].match > i && ts->t[i].match < end ? ts->t[i].match : end - 1;
}

static inline int c_angle(const Toks *ts, int i, int end) {
    int d = 0, left = TOK_ANGLE_MAX;
    for (int k = i; k < end && left-- > 0; k = tok_next(ts, k)) {
        if (tok_p(ts, k, '<')) d++;
        else if (tok_p(ts, k, '>')) { if (--d == 0) return k + 1; }
        else if (tok_p(ts, k, ';') || tok_p(ts, k, '{') || tok_p(ts, k, '}')) return i;
    }
    return i;
}

/* ALL_CAPS words are attribute or export macros, not function names. */
static inline bool c_shouting(const Toks *ts, int i) {
    const char *s = ts->raw + ts->t[i].off;
    bool letter = false;
    for (uint32_t k = 0; k < ts->t[i].len; k++) {
        if (s[k] >= 'a' && s[k] <= 'z') return false;
        if (s[k] >= 'A' && s[k] <= 'Z') letter = true;
    }
    return letter;
}

static const char *const C_ATTR[] = {
    "__attribute__", "__attribute", "__declspec", "alignas", "_Alignas", "decltype", "__asm__", "asm",
    "__asm", "noexcept", "throw", "explicit", "requires", "typeof", "__typeof__", "_Atomic",
    "__extension__", "_BitInt", "sizeof", "if", "for", "while", "switch", "return", "void", "int",
    "char", "long", "short", "unsigned", "signed", "float", "double", "bool", "_Bool", "const",
    "static_assert", "_Static_assert", "alignof", "auto", "static", "extern", "inline", NULL
};

/* Words that can only begin a new declaration when they follow a finished macro call. */
static const char *const C_START[] = {
    "typedef", "struct", "union", "enum", "class", "template", "namespace", "using", "static",
    "extern", "inline", NULL
};

static inline void c_scope(DeclVec *v, const Toks *ts, int i, int end, const char *cls, int nest) {
    static const char *const REC[] = { "struct", "union", "enum", "class", "interface" /* COM headers */, NULL };
    static const char *const ACCESS[] = { "public", "private", "protected", "signals", "slots", NULL };
    if (nest > 64) return;
    while (i < end) {
        if (tok_p(ts, i, ';') || tok_p(ts, i, '}') || tok_p(ts, i, ')')) { i++; continue; }
        if (tok_in(ts, i, ACCESS) && tok_p(ts, i + 1, ':')) { i += 2; continue; }
        if (tok_id(ts, i) && c_shouting(ts, i) && i + 1 < end && ts->t[i].nl && ts->t[i + 1].nl &&
            (tok_in(ts, i + 1, C_START) || (tok_id(ts, i + 1) && c_shouting(ts, i + 1)) || memmem(ts->raw + ts->t[i].off, ts->t[i].len, "BEGIN", 5))) {
            i++; /* `__BEGIN_DECLS` and the like */
            continue;
        }
        int first = i, k = i;
        if (tok_is(ts, k, "extern") && k + 1 < end && ts->t[k + 1].kind == TK_STR) {
            if (tok_p(ts, k + 2, '{')) {
                int e = c_close(ts, k + 2, end);
                c_scope(v, ts, k + 3, e, NULL, nest + 1);
                i = e + 1;
                continue;
            }
            k += 2;
        }
        if (tok_is(ts, k + 1, "namespace") && tok_id(ts, k) && (tok_is(ts, k, "export") || c_shouting(ts, k))) k++;
        if (tok_is(ts, k, "namespace") || (tok_is(ts, k, "inline") && tok_is(ts, k + 1, "namespace"))) {
            int b = k, nm = -1;
            while (b < end && !tok_p(ts, b, '{') && !tok_p(ts, b, ';') && !tok_p(ts, b, '=')) {
                if (tok_id(ts, b) && !tok_is(ts, b, "namespace") && !tok_is(ts, b, "inline")) nm = b;
                b = tok_next(ts, b);
            }
            if (tok_p(ts, b, '{')) {
                int e = c_close(ts, b, end);
                if (nm >= 0) decl_push(v, ts, first, first, nm, e, DK_TYPE, NULL);
                c_scope(v, ts, b + 1, e, NULL, nest + 1);
                i = e + 1;
                continue;
            }
        }
        bool is_typedef = false, eq = false, oper = false;
        int cand = -1, cand_first = first, cand_close = -1; /* function name candidate */
        int rec_kw = -1, body = -1, stop = -1;
        DeclKind rk = DK_STRUCT;
        while (k < end) {
            if (tok_p(ts, k, ';')) { stop = k; break; }
            if (tok_p(ts, k, '}')) { stop = k - 1; break; }
            if (tok_is(ts, k, "typedef")) is_typedef = true;
            if (tok_is(ts, k, "template") && tok_p(ts, k + 1, '<')) {
                int e = c_angle(ts, k + 1, end);
                k = e == k + 1 ? k + 2 : e;
                continue;
            }
            if (tok_is(ts, k, "operator") && !eq) {
                oper = true;
                cand = k;
                k++;
                if (tok_p(ts, k, '(')) k = tok_next(ts, k); /* operator()(...) */
                while (k < end && !tok_p(ts, k, '(') && !tok_p(ts, k, ';') && !tok_p(ts, k, '{')) k = tok_next(ts, k);
                if (tok_p(ts, k, '(')) { cand_close = c_close(ts, k, end); k = cand_close + 1; }
                continue;
            }
            if (tok_in(ts, k, REC) && cand < 0 && !eq && rec_kw < 0) {
                /* struct [attrs] [Name] [final] [: bases] { */
                int q = k + 1, nm = -1;
                DeclKind kk = tok_is(ts, k, "enum") ? DK_ENUM : tok_is(ts, k, "class") ? DK_CLASS : DK_STRUCT;
                if (tok_is(ts, q, "class") || tok_is(ts, q, "struct")) q++;
                while (q < end) {
                    if (tok_id(ts, q)) {
                        if (tok_p(ts, q + 1, '(')) {
                            if (nm >= 0) break; /* `struct S f(...)`: a function returning the record */
                            q = tok_next(ts, q + 1); /* attribute macro */
                            continue;
                        }
                        if (!tok_is(ts, q, "final") && !tok_in(ts, q, C_ATTR)) nm = q;
                        q++;
                    } else if (tok_p(ts, q, 'S') || tok_p(ts, q, '[')) q = tok_next(ts, q);
                    else if (tok_p(ts, q, '<')) { int e = c_angle(ts, q, end); if (e == q) break; q = e; }
                    else break;
                }
                int b = q;
                if (tok_p(ts, q, ':'))
                    while (b < end && !tok_p(ts, b, '{') && !tok_p(ts, b, ';') && !tok_p(ts, b, '}')) b = tok_next(ts, b);
                if (tok_p(ts, b, '{')) {
                    int e = c_close(ts, b, end);
                    rec_kw = k;
                    rk = kk;
                    if (nm >= 0) {
                        int le = tok_p(ts, e + 1, ';') ? e + 1 : e;
                        decl_push(v, ts, first, first, nm, le, kk, NULL);
                    }
                    if (kk != DK_ENUM && nm >= 0) {
                        char own[64] = "";
                        if (ts->t[nm].len < sizeof(own)) {
                            memcpy(own, ts->raw + ts->t[nm].off, ts->t[nm].len);
                            own[ts->t[nm].len] = '\0';
                        }
                        c_scope(v, ts, b + 1, e, own, nest + 1);
                    }
                    k = e + 1;
                    /* A record definition without `;` before the next line's declaration still ends here. */
                    if (k < end && !tok_p(ts, k, ';') && ts->t[k].nl && !is_typedef && tok_p(ts, e, '}') &&
                        !tok_p(ts, k, '*') && nm >= 0 && !tok_id(ts, k)) { stop = e; break; }
                    continue;
                }
                rk = kk;
                k++;
                continue;
            }
            if (tok_p(ts, k, '=')) eq = true;
            if (tok_p(ts, k, '<') && !eq) {
                int e = c_angle(ts, k, end);
                if (e != k) { k = e; continue; }
            }
            if (tok_p(ts, k, '(') && !eq && !is_typedef && k > first && tok_id(ts, k - 1) && !tok_in(ts, k - 1, C_ATTR)) {
                /* `EXPORT(int) f(void) {` and `DECLARE(x) static int f(void) {`: the later name wins,
                 * unless it is a trailing attribute macro. */
                if (cand < 0 || (!oper && !c_shouting(ts, k - 1))) {
                    if (cand >= 0 && cand == cand_first && ts->t[k - 1].line > ts->t[cand].line &&
                        cand_close + 1 < end && ts->t[cand_close + 1].nl) {
                        first = cand_first = cand_close + 1; /* macro call standing on its own line */
                    }
                    cand = k - 1;
                    cand_close = c_close(ts, k, end);
                }
                k = c_close(ts, k, end) + 1;
                /* `DECLARE_THING(x)` without a semicolon, then the next declaration */
                if (cand == cand_first && k < end && ts->t[k].nl &&
                    (tok_in(ts, k, C_START) || (tok_id(ts, k) && c_shouting(ts, k) && tok_in(ts, k + 1, C_START)))) { stop = k - 1; break; }
                continue;
            }
            if (tok_p(ts, k, ':') && cand >= 0 && !eq) {
                /* constructor initializers: name(args) or name{args}, comma separated */
                k++;
                while (k < end) {
                    while (k < end && (tok_id(ts, k) || tok_p(ts, k, 'S') || tok_p(ts, k, '.') || tok_p(ts, k, 'o'))) k++;
                    if (tok_p(ts, k, '<')) { int e = c_angle(ts, k, end); if (e == k) break; k = e; }
                    if (!tok_p(ts, k, '(') && !tok_p(ts, k, '{')) break;
                    k = c_close(ts, k, end) + 1;
                    if (tok_p(ts, k, ',')) k++;
                    else break;
                }
                continue;
            }
            if (tok_p(ts, k, '{')) {
                if (cand < 0 && !eq && rec_kw < 0 && !is_typedef && k - 2 > first && tok_id(ts, k - 1) &&
                    c_shouting(ts, k - 1) && tok_id(ts, k - 2) && !c_shouting(ts, k - 2) && !tok_in(ts, k - 2, C_ATTR))
                    cand = k - 2; /* `void encode ENCODE_PARAMS {`: parameter list from a macro */
                if (cand >= 0 && !eq) { body = k; break; }
                if (k == first + 1 && tok_id(ts, first) && c_shouting(ts, first)) {
                    /* `LIB_NAMESPACE_START {`: a macro opening a namespace */
                    stop = c_close(ts, k, end);
                    c_scope(v, ts, k + 1, stop, NULL, nest + 1);
                    break;
                }
                k = c_close(ts, k, end) + 1;
                /* `} x;` continues, `{...}` with nothing recognizable ends the declaration */
                if (!eq && rec_kw < 0) { stop = k - 1; break; }
                continue;
            }
            k = tok_next(ts, k);
        }
        if (body >= 0) {
            int e = c_close(ts, body, end);
            while (tok_is(ts, e + 1, "catch") && tok_p(ts, e + 2, '(')) { /* function try block */
                int b = c_close(ts, e + 2, end) + 1;
                if (!tok_p(ts, b, '{')) break;
                e = c_close(ts, b, end);
            }
            /* A lone `NAME(args) {` is a macro (test case, module init) unless it is a constructor. */
            bool ctor = cls && (size_t)ts->t[cand].len == strlen(cls) &&
                        memcmp(ts->raw + ts->t[cand].off, cls, ts->t[cand].len) == 0;
            if (cand > cand_first || ctor) decl_push(v, ts, first, first, cand, e, DK_FN, NULL);
            i = e + 1;
            continue;
        }
        if (stop < 0) stop = end - 1;
        if (is_typedef && tok_p(ts, stop, ';')) {
            int nm = -1;
            for (int q = first; q < stop; q = tok_next(ts, q)) {
                if (tok_id(ts, q) && tok_p(ts, q + 1, '(') && tok_in(ts, q, C_ATTR) && ts->raw[ts->t[q].off] == '_') { q++; continue; }
                if (tok_id(ts, q) && !(tok_p(ts, q + 1, '(') && c_shouting(ts, q) && nm >= 0)) nm = q;
                /* function pointer: typedef R (*name)(args); */
                if (tok_p(ts, q, '(') && tok_p(ts, ts->t[q].match + 1, '(')) {
                    int m = ts->t[q].match;
                    while (m > q && !tok_id(ts, m)) m = tok_p(ts, m, ']') && ts->t[m].match > q ? ts->t[m].match - 1 : m - 1;
                    if (m > q) { nm = m; break; }
                }
                if (tok_p(ts, q, ',')) break; /* typedef struct S S, *PS; */
                if (tok_p(ts, q, '<')) { int e = c_angle(ts, q, stop); if (e > q) { q = e; if (q >= stop) break; if (tok_id(ts, q)) nm = q; } }
            }
            if (nm > first) {
                decl_push(v, ts, first, first, nm, stop, rec_kw >= 0 ? rk : DK_TYPE, NULL);
                if (rec_kw >= 0 && v->len > 0) {
                    Decl *d = &v->items[v->len - 1];
                    char nmbuf[96];
                    snprintf(nmbuf, sizeof(nmbuf), "%.*s", (int)(ts->t[nm].len < 90 ? ts->t[nm].len : 90), ts->raw + ts->t[nm].off);
                    snprintf(d->sig, sizeof(d->sig), "typedef %s { ... } %s;",
                             rk == DK_ENUM ? "enum" : tok_is(ts, rec_kw, "union") ? "union" : "struct", nmbuf);
                    d->def_line = ts->t[first].line;
                }
            }
        }
        i = stop + 1 > i ? stop + 1 : i + 1;
    }
}

static inline void scan_c(const char *raw, size_t len, DeclVec *out) {
    if (len > UINT32_MAX / 2) return;
    Toks ts = { raw, len, NULL, 0, 0, false };
    c_lex(&ts, out);
    if (!ts.oom && ts.n > 0) c_scope(out, &ts, 0, ts.n, NULL, 0);
    if (out->len > 1) qsort(out->items, (size_t)out->len, sizeof(Decl), decl_cmp);
    free(ts.t);
}

#endif
