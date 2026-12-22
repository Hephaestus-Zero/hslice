/*
 * scan_go.h - Go declaration scanner: functions, methods (`Type.Method`) and package-level types,
 * grouped `type ( ... )` specs included. Checked against go/parser.
 */
#ifndef HEPH_SCAN_GO_H
#define HEPH_SCAN_GO_H

#include "scan_tok.h"

static inline void go_lex(Toks *ts) {
    const char *r = ts->raw;
    size_t n = ts->len, p = 0;
    int line = 1;
    bool nl = true;
    TokStack s = {0};
    if (n >= 3 && memcmp(r, "\xEF\xBB\xBF", 3) == 0) p = 3;
    while (p < n && !ts->oom) {
        unsigned char c = (unsigned char)r[p];
        if (c == '\n') { line++; nl = true; p++; continue; }
        if (c == ' ' || c == '\t' || c == '\r') { p++; continue; }
        if (c == '/' && p + 1 < n && r[p + 1] == '/') { while (p < n && r[p] != '\n') p++; continue; }
        if (c == '/' && p + 1 < n && r[p + 1] == '*') {
            p += 2;
            while (p < n && !(r[p] == '*' && p + 1 < n && r[p + 1] == '/')) { if (r[p] == '\n') { line++; nl = true; } p++; }
            p = p + 2 < n ? p + 2 : n;
            continue;
        }
        size_t a = p;
        int l0 = line;
        if (c == '`') {
            p++;
            while (p < n && r[p] != '`') { if (r[p] == '\n') line++; p++; }
            if (p < n) p++;
            tok_push(ts, TK_STR, 0, a, p - a, l0, line, nl);
        } else if (c == '"' || c == '\'') {
            p++;
            while (p < n && (unsigned char)r[p] != c && r[p] != '\n') p += (r[p] == '\\' && p + 1 < n && r[p + 1] != '\n') ? 2 : 1;
            if (p < n && (unsigned char)r[p] == c) p++;
            if (p > n) p = n;
            tok_push(ts, TK_STR, 0, a, p - a, line, line, nl);
        } else if (tok_id_start(c) && c != '$') {
            while (p < n && tok_id_char((unsigned char)r[p]) && r[p] != '$') p++;
            tok_push(ts, TK_ID, 0, a, p - a, line, line, nl);
        } else if (c >= '0' && c <= '9') {
            while (p < n && (tok_id_char((unsigned char)r[p]) || r[p] == '.')) p++;
            tok_push(ts, TK_NUM, 0, a, p - a, line, line, nl);
        } else {
            p++;
            if (tok_push(ts, TK_P, (char)c, a, 1, line, line, nl)) tok_pair(ts, &s);
        }
        nl = false;
    }
    free(s.st);
}

/* Does an automatic semicolon stand between tokens i-1 and i? */
static inline bool go_semi(const Toks *ts, int i) {
    if (i <= 0 || i >= ts->n || !ts->t[i].nl) return i >= ts->n;
    const Tok *k = &ts->t[i - 1];
    return k->kind != TK_P || k->ch == ')' || k->ch == ']' || k->ch == '}';
}

/* Last token of a type spec or bodiless function: up to the next (automatic) semicolon. */
static inline int go_spec_end(const Toks *ts, int i, int end) {
    int k = i;
    while (k < end) {
        if (tok_p(ts, k, ';') || tok_p(ts, k, ')') || tok_p(ts, k, '}') || (k > i && go_semi(ts, k))) return k - 1;
        k = tok_next(ts, k);
    }
    return end - 1;
}

static inline void go_type(DeclVec *v, const Toks *ts, int first, int nm, int last) {
    int k = nm + 1;
    if (tok_p(ts, k, '[') && ts->t[k].match > k && ts->t[k].match < last) { /* type parameters or array length */
        int e = ts->t[k].match + 1;
        if (tok_is(ts, e, "struct") || tok_is(ts, e, "interface")) k = e;
    }
    if (tok_p(ts, k, '=')) k++;
    decl_push(v, ts, first, first, nm, last, tok_is(ts, k, "interface") ? DK_IFACE : tok_is(ts, k, "struct") ? DK_STRUCT : DK_TYPE, NULL);
}

static inline void scan_go(const char *raw, size_t len, DeclVec *out) {
    if (len > UINT32_MAX / 2) return;
    Toks tk = { raw, len, NULL, 0, 0, false }, *ts = &tk;
    go_lex(ts);
    for (int i = 0; !ts->oom && i < ts->n;) {
        if (!ts->t[i].nl && i > 0 && !tok_p(ts, i - 1, ';')) { i = tok_next(ts, i); continue; }
        if (tok_is(ts, i, "func")) {
            int nm = i + 1;
            char recv[64] = "";
            if (tok_p(ts, nm, '(') && ts->t[nm].match > nm) { /* receiver: (x *Type[T]) */
                int e = ts->t[nm].match;
                for (int q = nm + 1; q < e; q = tok_next(ts, q)) if (tok_id(ts, q)) tok_copy(ts, q, recv, sizeof(recv));
                nm = e + 1;
            }
            if (tok_id(ts, nm)) {
                int k = nm + 1, last = -1;
                while (k < ts->n) {
                    if (tok_p(ts, k, '{')) {
                        if (tok_is(ts, k - 1, "struct") || tok_is(ts, k - 1, "interface")) { k = tok_next(ts, k); continue; }
                        last = ts->t[k].match > k ? ts->t[k].match : ts->n - 1;
                        break;
                    }
                    if (tok_p(ts, k, ';') || (k > nm + 1 && go_semi(ts, k))) break;
                    k = tok_next(ts, k);
                }
                if (last < 0) last = k - 1; /* implemented in assembly */
                decl_push(out, ts, i, i, nm, last, DK_FN, recv);
                i = last + 1;
                continue;
            }
        } else if (tok_is(ts, i, "type")) {
            if (tok_p(ts, i + 1, '(') && ts->t[i + 1].match > 0) {
                int e = ts->t[i + 1].match;
                for (int q = i + 2; q < e;) {
                    if (!tok_id(ts, q)) { q++; continue; }
                    int last = go_spec_end(ts, q, e);
                    go_type(out, ts, q, q, last);
                    q = last + 1;
                }
                i = e + 1;
                continue;
            }
            if (tok_id(ts, i + 1)) {
                int last = go_spec_end(ts, i + 1, ts->n);
                go_type(out, ts, i, i + 1, last);
                i = last + 1;
                continue;
            }
        }
        i = tok_next(ts, i);
    }
    if (out->len > 1) qsort(out->items, (size_t)out->len, sizeof(Decl), decl_cmp);
    free(ts->t);
}

#endif
