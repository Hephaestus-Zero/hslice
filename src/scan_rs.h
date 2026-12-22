/*
 * scan_rs.h - Rust item scanner: fn, struct, enum, union, trait, type, const, static and
 * macro_rules! at any depth; functions of an impl or trait are named `Type.method`.
 *
 * Items inside an item-level macro call are reported too, those inside expression macros are not; a macro_rules! body contributes the items it names literally. Checked against `syn`.
 */
#ifndef HEPH_SCAN_RS_H
#define HEPH_SCAN_RS_H

#include "scan_tok.h"

/* Raw string starting at a (after any b/c prefix), cursor past it; returns a when it is none. */
static inline size_t rs_raw_string(const char *r, size_t n, size_t a, int *line) {
    size_t p = a, h = 0;
    if (p >= n || r[p] != 'r') return a;
    p++;
    while (p < n && r[p] == '#') { h++; p++; }
    if (p >= n || r[p] != '"') return a;
    for (p++; p < n; p++) {
        if (r[p] == '\n') (*line)++;
        if (r[p] != '"') continue;
        size_t k = 0;
        while (k < h && p + 1 + k < n && r[p + 1 + k] == '#') k++;
        if (k == h) return p + 1 + h;
    }
    return n;
}

static inline void rs_lex(Toks *ts) {
    const char *r = ts->raw;
    size_t n = ts->len, p = 0;
    int line = 1;
    bool nl = true;
    TokStack s = {0};
    if (n > 2 && r[0] == '#' && r[1] == '!' && r[2] != '[') while (p < n && r[p] != '\n') p++;
    while (p < n && !ts->oom) {
        unsigned char c = (unsigned char)r[p];
        if (c == '\n') { line++; nl = true; p++; continue; }
        if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v') { p++; continue; }
        if (c == 0xEF && p == 0 && n > 3) { p = 3; continue; }
        if (c == '/' && p + 1 < n && r[p + 1] == '/') { while (p < n && r[p] != '\n') p++; continue; }
        if (c == '/' && p + 1 < n && r[p + 1] == '*') { /* nests */
            int d = 0;
            while (p < n) {
                if (r[p] == '/' && p + 1 < n && r[p + 1] == '*') { d++; p += 2; }
                else if (r[p] == '*' && p + 1 < n && r[p + 1] == '/') { p += 2; if (--d == 0) break; }
                else { if (r[p] == '\n') line++; p++; }
            }
            continue;
        }
        size_t a = p;
        int l0 = line;
        size_t pre = ((c == 'b' || c == 'c') && p + 1 < n && (r[p + 1] == '"' || r[p + 1] == 'r' || (c == 'b' && r[p + 1] == '\''))) ? 1 : 0;
        size_t e = rs_raw_string(r, n, a + pre, &line);
        if (e != a + pre) {
            p = e;
            tok_push(ts, TK_STR, 0, a, p - a, l0, line, nl);
        } else if (r[a + pre] == '"') {
            p = a + pre + 1;
            while (p < n && r[p] != '"') {
                if (r[p] == '\\' && p + 1 < n) p++;
                if (r[p] == '\n') line++;
                p++;
            }
            if (p < n) p++;
            tok_push(ts, TK_STR, 0, a, p - a, l0, line, nl);
        } else if (r[a + pre] == '\'') {
            size_t q = a + pre + 1;
            if (q < n && r[q] == '\\') { /* escaped character */
                q += 2;
                while (q < n && r[q] != '\'' && r[q] != '\n') q++;
                p = q < n ? q + 1 : n;
                tok_push(ts, TK_STR, 0, a, p - a, line, line, nl);
            } else {
                size_t u = q; /* one UTF-8 character, then a quote? */
                if (u < n) u++;
                while (u < n && ((unsigned char)r[u] & 0xC0) == 0x80) u++;
                if (u < n && r[u] == '\'') { p = u + 1; tok_push(ts, TK_STR, 0, a, p - a, line, line, nl); if (r[q] == '\n') line++; }
                else { /* lifetime */
                    p = q;
                    while (p < n && tok_id_char((unsigned char)r[p])) p++;
                    tok_push(ts, TK_NUM, 0, a, p - a, line, line, nl);
                }
            }
        } else if (tok_id_start(c) && c != '$') {
            if (c == 'r' && p + 2 < n && r[p + 1] == '#' && tok_id_start((unsigned char)r[p + 2])) { p += 2; a = p; }
            while (p < n && tok_id_char((unsigned char)r[p]) && r[p] != '$') p++;
            tok_push(ts, TK_ID, 0, a, p - a, line, line, nl);
        } else if (c >= '0' && c <= '9') {
            while (p < n && (tok_id_char((unsigned char)r[p]) ||
                             (r[p] == '.' && p + 1 < n && r[p + 1] >= '0' && r[p + 1] <= '9'))) p++;
            tok_push(ts, TK_NUM, 0, a, p - a, line, line, nl);
        } else {
            char ch = (char)c, d = p + 1 < n ? r[p + 1] : '\0';
            size_t l = 1;
            if (c == '-' && d == '>') { ch = 'A'; l = 2; }
            else if (c == '=' && (d == '>' || d == '=')) { ch = 'o'; l = 2; }
            else if (c == ':' && d == ':') { ch = 'S'; l = 2; }
            else if ((c == '!' || c == '<') && d == '=') { ch = 'o'; l = 2; }
            p += l;
            if (tok_push(ts, TK_P, ch, a, l, line, line, nl)) tok_pair(ts, &s);
        }
        nl = false;
    }
    free(s.st);
}

/* Steps over `<...>` starting at i; returns i when it is not balanced. */
static inline int rs_angle(const Toks *ts, int i, int end) {
    int d = 0, left = TOK_ANGLE_MAX;
    for (int k = i; k < end && left-- > 0; k = tok_next(ts, k)) {
        if (tok_p(ts, k, '<')) d++;
        else if (tok_p(ts, k, '>')) { if (--d == 0) return k + 1; }
        else if (tok_p(ts, k, ';') || tok_p(ts, k, '}') || tok_p(ts, k, ')')) return i;
    }
    return i;
}

/* An opening bracket that never closes: nothing after it can be delimited. */
static inline bool rs_open(const Toks *ts, int i) {
    return (tok_p(ts, i, '(') || tok_p(ts, i, '[') || tok_p(ts, i, '{')) && ts->t[i].match < 0;
}

/* First `{` or `;` of an item head at bracket depth zero; `end` when neither follows. */
static inline int rs_head_end(const Toks *ts, int i, int end) {
    while (i < end) {
        if (tok_p(ts, i, '{') || tok_p(ts, i, ';')) return i;
        if (tok_p(ts, i, '}') || tok_p(ts, i, ')') || tok_p(ts, i, ']') || rs_open(ts, i)) return end;
        if (tok_p(ts, i, '<')) { int e = rs_angle(ts, i, end); if (e == i) return end; i = e; }
        else i = tok_next(ts, i);
    }
    return end;
}

/* First token of the item whose keyword is at i: qualifiers, visibility and attributes before it. */
static inline int rs_first(const Toks *ts, int i, int from, int *sig) {
    static const char *const QUAL[] = { "pub", "default", "async", "unsafe", "const", "extern", "safe", "auto", NULL };
    for (;;) {
        if (i - 1 >= from && tok_in(ts, i - 1, QUAL)) i--;
        else if (i - 2 >= from && ts->t[i - 1].kind == TK_STR && tok_is(ts, i - 2, "extern")) i -= 2;
        else if (tok_p(ts, i - 1, ')') && ts->t[i - 1].match - 1 >= from && tok_is(ts, ts->t[i - 1].match - 1, "pub")) i = ts->t[i - 1].match - 1;
        else break;
    }
    *sig = i;
    while (tok_p(ts, i - 1, ']') && ts->t[i - 1].match - 1 >= from && tok_p(ts, ts->t[i - 1].match - 1, '#')) i = ts->t[i - 1].match - 1;
    return i;
}

static inline void rs_walk(DeclVec *v, const Toks *ts, int from, int end, const char *prefix, bool in_fn, int nest) {
    if (nest > 100) return;
    for (int i = from; i < end; i++) {
        if (tok_p(ts, i, '#')) { /* attribute */
            int b = tok_p(ts, i + 1, '!') ? i + 2 : i + 1;
            if (tok_p(ts, b, '[') && ts->t[b].match > b) i = ts->t[b].match;
            continue;
        }
        if (!tok_id(ts, i)) continue;
        int sig, first;
        if (tok_p(ts, i + 1, '!') && ts->t[i].off + ts->t[i].len == ts->t[i + 1].off) { /* not `if !x {` */
            bool rules = tok_is(ts, i, "macro_rules") && tok_id(ts, i + 2);
            int b = tok_id(ts, i + 2) ? i + 3 : i + 2;
            if (b >= end || ts->t[b].kind != TK_P || ts->t[b].match < b || !strchr("([{", ts->t[b].ch)) continue;
            int e = ts->t[b].match;
            if (rules) {
                first = rs_first(ts, i, from, &sig);
                decl_push(v, ts, first, sig, i + 2, tok_p(ts, b, '{') ? e : e + 1, DK_MACRO, NULL);
                rs_walk(v, ts, b + 1, e, NULL, false, nest + 1); /* items it defines under a fixed name */
            } else if (!in_fn) rs_walk(v, ts, b + 1, e, prefix, false, nest + 1);
            i = e;
            continue;
        }
        if (tok_is(ts, i, "impl") && !in_fn) {
            int k = i + 1, h, name = -1;
            if (tok_p(ts, k, '<')) k = rs_angle(ts, k, end);
            h = rs_head_end(ts, k, end);
            if (!tok_p(ts, h, '{') || ts->t[h].match < 0) continue;
            for (int q = k; q < h && !tok_is(ts, q, "where");) {
                if (tok_is(ts, q, "for") && !tok_p(ts, q + 1, '<')) name = -1;
                else if (tok_id(ts, q) && !tok_is(ts, q, "dyn") && !tok_is(ts, q, "mut") && !tok_is(ts, q, "const")) name = q;
                if (tok_p(ts, q, '<')) { int e = rs_angle(ts, q, h); q = e == q ? q + 1 : e; }
                else q = tok_next(ts, q);
            }
            char ty[64];
            tok_copy(ts, name, ty, sizeof(ty));
            rs_walk(v, ts, h + 1, ts->t[h].match, ty[0] ? ty : NULL, false, nest + 1);
            i = ts->t[h].match;
            continue;
        }
        if (!tok_id(ts, i + 1)) continue;
        DeclKind kind;
        int nm = i + 1, last;
        if (tok_is(ts, i, "fn")) {
            int k = nm + 1;
            if (!tok_p(ts, k, '(') && !tok_p(ts, k, '<')) continue;
            int h = rs_head_end(ts, k, end);
            if (h >= end) continue;
            last = tok_p(ts, h, '{') && ts->t[h].match > h ? ts->t[h].match : h;
            first = rs_first(ts, i, from, &sig);
            decl_push(v, ts, first, sig, nm, last, DK_FN, prefix);
            if (last > h) rs_walk(v, ts, h + 1, last, NULL, true, nest + 1);
            i = last;
            continue;
        }
        if (tok_is(ts, i, "struct")) kind = DK_STRUCT;
        else if (tok_is(ts, i, "union") && (tok_p(ts, nm + 1, '{') || tok_p(ts, nm + 1, '<'))) kind = DK_STRUCT;
        else if (tok_is(ts, i, "enum")) kind = DK_ENUM;
        else if (tok_is(ts, i, "trait")) kind = DK_TRAIT;
        else if (tok_is(ts, i, "type")) kind = DK_TYPE;
        else if (tok_is(ts, i, "const") || tok_is(ts, i, "static")) {
            if (tok_is(ts, nm, "mut")) nm++;
            /* const generic parameters look alike: `<const N: usize>` */
            if (!tok_id(ts, nm) || !tok_p(ts, nm + 1, ':') || tok_p(ts, i - 1, '<') || tok_p(ts, i - 1, ',')) continue;
            kind = DK_CONST;
        } else continue;
        first = rs_first(ts, i, from, &sig);
        if (kind == DK_CONST || kind == DK_TYPE) {
            last = nm;
            while (last < end && !tok_p(ts, last, ';') && !tok_p(ts, last, '}') && !rs_open(ts, last)) last = tok_next(ts, last);
            if (!tok_p(ts, last, ';')) continue;
            decl_push(v, ts, first, sig, nm, last, kind, NULL);
            rs_walk(v, ts, nm, last, NULL, true, nest + 1); /* items inside `const X: T = { ... };` */
            i = last;
            continue;
        }
        int h = rs_head_end(ts, nm + 1, end);
        if (h >= end) continue;
        last = tok_p(ts, h, '{') && ts->t[h].match > h ? ts->t[h].match : h;
        decl_push(v, ts, first, sig, nm, last, kind, NULL);
        if (kind == DK_TRAIT && last > h) {
            char ty[64];
            tok_copy(ts, nm, ty, sizeof(ty));
            rs_walk(v, ts, h + 1, last, ty[0] ? ty : NULL, false, nest + 1);
        }
        i = last;
    }
}

static inline void scan_rs(const char *raw, size_t len, DeclVec *out) {
    if (len > UINT32_MAX / 2) return;
    Toks ts = { raw, len, NULL, 0, 0, false };
    rs_lex(&ts);
    if (!ts.oom && ts.n > 0) rs_walk(out, &ts, 0, ts.n, NULL, false, 0);
    if (out->len > 1) qsort(out->items, (size_t)out->len, sizeof(Decl), decl_cmp);
    free(ts.t);
}

#endif
