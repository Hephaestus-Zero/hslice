/*
 * scan_py.h - Python declaration scanner: every `def`, `async def` and `class` at any depth.
 *
 * Works on logical lines (brackets, triple quotes and `\` continuations joined). A block ends with
 * the last logical line before one indented no deeper than its header. Checked against `ast`.
 */
#ifndef HEPH_SCAN_PY_H
#define HEPH_SCAN_PY_H

#include "scan_tok.h"

typedef struct {
    const char *r;
    size_t n, p;
    int line;
    int depth;
} PyLex;

/* Is the string opening at p an f- or t-string? Looks back over its prefix letters. */
static inline bool py_is_f(const PyLex *x) {
    size_t a = x->p;
    bool f = false;
    while (a > 0 && x->p - a < 3 && strchr("rRbBuUfFtT", x->r[a - 1])) {
        a--;
        if (strchr("fFtT", x->r[a])) f = true;
    }
    return f && !(a > 0 && tok_id_char((unsigned char)x->r[a - 1]));
}

static inline void py_string(PyLex *x);

/* `{...}` replacement field; the cursor is on `{`. */
static inline void py_field(PyLex *x, char quote, bool triple) {
    int br = 0;
    bool spec = false;
    if (++x->depth > 60) { x->p = x->n; return; }
    x->p++;
    while (x->p < x->n) {
        char c = x->r[x->p];
        if (c == '\n') { if (!triple && spec) break; x->line++; x->p++; }
        else if (spec) {
            if (c == '{') py_field(x, quote, triple);
            else if (c == '}') { x->p++; break; }
            else if (c == quote && !triple) break;
            else x->p++;
        } else if (c == '"' || c == '\'') {
            /* Before 3.12 the enclosing quote could not appear here; a lone one ends a broken field. */
            py_string(x);
        } else if (c == '#') { while (x->p < x->n && x->r[x->p] != '\n') x->p++; }
        else {
            if (c == '(' || c == '[' || c == '{') br++;
            else if (c == ')' || c == ']') br--;
            else if (c == '}') { if (br <= 0) { x->p++; break; } br--; }
            else if (c == ':' && br <= 0) spec = true;
            x->p++;
        }
    }
    x->depth--;
}

/* String literal; the cursor is on its opening quote. */
static inline void py_string(PyLex *x) {
    const char *r = x->r;
    char q = r[x->p];
    bool f = py_is_f(x);
    bool triple = x->p + 2 < x->n && r[x->p + 1] == q && r[x->p + 2] == q;
    x->p += triple ? 3 : 1;
    while (x->p < x->n) {
        char c = r[x->p];
        if (c == '\\' && x->p + 1 < x->n) {
            if (r[x->p + 1] == '\r' && x->p + 2 < x->n && r[x->p + 2] == '\n') x->p++;
            if (r[x->p + 1] == '\n') x->line++;
            x->p += (f && r[x->p + 1] == '{') ? 1 : 2;
        } else if (c == q && !triple) { x->p++; return; }
        else if (c == q && x->p + 2 < x->n && r[x->p + 1] == q && r[x->p + 2] == q) { x->p += 3; return; }
        else if (c == '\n') { if (!triple) return; x->line++; x->p++; }
        else if (f && c == '{') { if (x->p + 1 < x->n && r[x->p + 1] == '{') x->p += 2; else py_field(x, q, triple); }
        else x->p++;
    }
    if (x->p > x->n) x->p = x->n;
}

typedef struct { int decl; int indent; bool cls; } PyOpen;

static inline bool py_word(const char *r, size_t n, size_t p, const char *w) {
    size_t l = strlen(w);
    return p + l < n && memcmp(r + p, w, l) == 0 && !tok_id_char((unsigned char)r[p + l]);
}

static inline void scan_py(const char *raw, size_t len, DeclVec *out) {
    PyLex x = { raw, len, 0, 1, 0 };
    PyOpen *st = NULL;
    int sp = 0, cap = 0, last_end = 1, deco = 0, deco_indent = 0;
    if (len >= 3 && memcmp(raw, "\xEF\xBB\xBF", 3) == 0) x.p = 3;
    while (x.p < len) {
        /* indentation */
        int ind = 0;
        while (x.p < len && (raw[x.p] == ' ' || raw[x.p] == '\t' || raw[x.p] == '\f')) {
            ind = raw[x.p] == '\t' ? (ind / 8 + 1) * 8 : raw[x.p] == '\f' ? 0 : ind + 1;
            x.p++;
        }
        if (x.p >= len) break;
        if (raw[x.p] == '\n') { x.line++; x.p++; continue; }
        if (raw[x.p] == '\r') { x.p++; continue; }
        if (raw[x.p] == '#') { while (x.p < len && raw[x.p] != '\n') x.p++; continue; }

        while (sp > 0 && st[sp - 1].indent >= ind) out->items[st[--sp].decl].end_line = last_end;
        size_t a = x.p, q = a;
        int line = x.line;
        bool cls = false, is_decl = false;
        if (raw[a] == '@') { if (!deco) { deco = line; deco_indent = ind; } }
        else {
            if (py_word(raw, len, q, "async")) { q += 5; while (q < len && (raw[q] == ' ' || raw[q] == '\t')) q++; }
            cls = q == a && py_word(raw, len, q, "class");
            is_decl = cls || py_word(raw, len, q, "def");
            if (is_decl) {
                q += cls ? 5 : 3;
                while (q < len && (raw[q] == ' ' || raw[q] == '\t' || raw[q] == '\\' || raw[q] == '\n')) q++;
                size_t b = q;
                while (b < len && tok_id_char((unsigned char)raw[b]) && raw[b] != '$') b++;
                int had = out->len;
                char prefix[64] = "";
                if (!cls && sp > 0 && st[sp - 1].cls) {
                    const char *cn = out->items[st[sp - 1].decl].name;
                    if (strlen(cn) < sizeof(prefix)) memcpy(prefix, cn, strlen(cn) + 1);
                }
                decl_add(out, raw, len, deco && deco_indent == ind ? deco : line, a, q, b - q, line, line, cls ? DK_CLASS : DK_FN, prefix);
                if (out->len > had) {
                    if (sp == cap) {
                        int nc = cap ? cap * 2 : 32;
                        PyOpen *g = realloc(st, (size_t)nc * sizeof(PyOpen));
                        if (!g) break;
                        st = g;
                        cap = nc;
                    }
                    st[sp++] = (PyOpen){ had, ind, cls };
                }
            }
            deco = 0;
        }
        /* rest of the logical line */
        int br = 0;
        last_end = line;
        while (x.p < len) {
            char c = raw[x.p];
            if (c == '\n') {
                x.line++;
                x.p++;
                if (br <= 0) break;
            } else if (c == '#') { while (x.p < len && raw[x.p] != '\n') x.p++; }
            else if (c == '"' || c == '\'') { py_string(&x); last_end = x.line; }
            else if (c == '\\' && x.p + 1 < len && (raw[x.p + 1] == '\n' || raw[x.p + 1] == '\r')) {
                x.p += raw[x.p + 1] == '\r' ? 3 : 2;
                x.line++;
                if (x.p > len) x.p = len;
            } else {
                if (c == '(' || c == '[' || c == '{') br++;
                else if (c == ')' || c == ']' || c == '}') br--;
                if (c != ' ' && c != '\t' && c != '\r') last_end = x.line;
                x.p++;
            }
        }
    }
    while (sp > 0) out->items[st[--sp].decl].end_line = last_end;
    free(st);
}

#endif
