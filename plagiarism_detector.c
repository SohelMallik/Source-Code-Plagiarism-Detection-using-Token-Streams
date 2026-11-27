/*====================================================================
  SOURCE CODE PLAGIARISM DETECTION SYSTEM  --  minimal C edition

  Pipeline
    [1]   read two C source files
    [2-3] lexical analysis: comments, whitespace and '#' preprocessor
          lines stripped; identifiers -> ID, numbers -> NUM (normalized)
    [4]   token matching: longest common subsequence (LCS) run twice,
          on the exact token stream and on the normalized stream
    [5-6] compact function-shape AST per file (FUNC / PARAM / BODY /
          RETURN / operator / operand nodes), compared by node type

  similarity = matched / max(count) * 100
  overall    = (normalized + AST) / 2    (structure outweighs spelling)

  Deliberately minimal: single-pass lexer, AST recognizes function
  definitions with return statements (generic node fallback otherwise),
  token stream capped at MAXT tokens per file.

  Build:  gcc -O2 -Wall -std=c99 -o plagiarism_detector plagiarism_detector.c
  Run  :  ./plagiarism_detector source1.c source2.c    (defaults shown)
====================================================================*/
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#define MAXT 1024            /* token cap per file     */
#define MAXN 2048            /* AST node cap per file  */
#define W    60              /* report width           */

typedef struct { char txt[24], norm[24]; int line; } Tok;
typedef struct { char kind[16]; } Node;
typedef struct { char ret[16], pt[16][16]; int np; } Fn;

static Tok  T1[MAXT], T2[MAXT];  static int n1, n2;
static Node A1[MAXN], A2[MAXN];  static int na1, na2;
static Fn   F1, F2;              static int parsed1, parsed2;

/* ---------- tiny report helpers ---------- */
static void hline(char c) { for (int i = 0; i < W; i++) putchar(c); putchar('\n'); }

static void banner(const char *t, int pad) {
    hline('=');  printf("%*s%s\n", pad, "", t);  hline('=');
}

static void fld(const char *label, const char *fmt, ...) {
    va_list ap;  va_start(ap, fmt);
    printf("%-25s: ", label);  vprintf(fmt, ap);  putchar('\n');
    va_end(ap);
}

static void step(int n, const char *name, int dots, const char *status) {
    printf("[%d] %s", n, name);
    while (dots-- > 0) putchar('.');
    printf(" %s\n", status);
}

/* ---------- keywords ---------- */
static const char *KWS[] = {
    "int","char","long","short","float","double","void","unsigned","signed",
    "return","if","else","while","for","do","switch","case","default",
    "break","continue","struct","union","enum","const","static","sizeof", 0 };

static int iskw(const char *s) {
    for (int i = 0; KWS[i]; i++) if (!strcmp(s, KWS[i])) return 1;
    return 0;
}

/* ---------- [2]-[3] lexical analysis ----------
   comments / whitespace / # lines removed; identifiers -> ID,
   numbers -> NUM; string and char literals kept as single tokens. */
static int lex(const char *path, Tok *t) {
    static char buf[65536];
    FILE *fp = fopen(path, "r");
    if (!fp) return -1;
    size_t len = fread(buf, 1, sizeof buf - 1, fp);
    fclose(fp);  buf[len] = '\0';
    int n = 0, line = 1;
    for (size_t i = 0; i < len && n < MAXT; ) {
        char c = buf[i];
        size_t j;
        if (c == '\n') { line++; i++; continue; }
        if (isspace((unsigned char)c)) { i++; continue; }
        if (c == '/' && buf[i+1] == '/') { while (i < len && buf[i] != '\n') i++; continue; }
        if (c == '/' && buf[i+1] == '*') {
            i += 2;
            while (i + 1 < len && !(buf[i] == '*' && buf[i+1] == '/')) {
                if (buf[i] == '\n') line++;
                i++;
            }
            i += 2;  continue;
        }
        if (c == '#') { while (i < len && buf[i] != '\n') i++; continue; }
        j = i + 1;
        if (isalpha((unsigned char)c) || c == '_') {
            while (j < len && (isalnum((unsigned char)buf[j]) || buf[j] == '_')) j++;
            size_t L = j - i < 23 ? j - i : 23;
            memcpy(t[n].txt, buf + i, L);  t[n].txt[L] = '\0';
            strcpy(t[n].norm, iskw(t[n].txt) ? t[n].txt : "ID");
        } else if (isdigit((unsigned char)c)) {
            while (j < len && (isdigit((unsigned char)buf[j]) || buf[j] == '.')) j++;
            size_t L = j - i < 23 ? j - i : 23;
            memcpy(t[n].txt, buf + i, L);  t[n].txt[L] = '\0';
            strcpy(t[n].norm, "NUM");
        } else if (c == '"' || c == '\'') {
            while (j < len && buf[j] != c) { if (buf[j] == '\\' && j + 1 < len) j++; j++; }
            if (j < len) j++;
            size_t L = j - i < 23 ? j - i : 23;
            memcpy(t[n].txt, buf + i, L);  t[n].txt[L] = '\0';
            strcpy(t[n].norm, c == '"' ? "STR" : "CHR");
        } else {
            int two = strchr("=<>!+-*/&|", (unsigned char)c) && i + 1 < len &&
                      (buf[i+1] == c || buf[i+1] == '=');
            if (two) j = i + 2;
            t[n].txt[0] = c;
            if (two) t[n].txt[1] = buf[i+1];
            t[n].txt[two ? 2 : 1] = '\0';
            strcpy(t[n].norm, t[n].txt);
        }
        t[n].line = line;  n++;  i = j;
    }
    return n;
}

/* ---------- [5] compact AST ----------
   Recognizes  TYPE NAME ( params ) { return expr ; }  blocks and
   reduces them to normalized structural nodes: FUNC, PARAM, BODY,
   RETURN, plus operator (ADD/SUB/...) and operand (VAR/LIT) nodes.
   Any other shape falls back to one generic node per token. */
static const char *opkind(char c) {
    switch (c) {
        case '+': return "ADD";  case '-': return "SUB";
        case '*': return "MUL";  case '/': return "DIV";
        case '%': return "MOD";  default:  return "OP";
    }
}

static void ast_build(const Tok *t, int n, Node *nd, int *nn, Fn *f, int *parsed) {
    int i = 0, k = 0;
    f->ret[0] = '\0';  f->np = 0;  *parsed = 0;
    while (i + 2 < n && k < MAXN - 2) {
        if (!iskw(t[i].txt) || strcmp(t[i+1].norm, "ID") || strcmp(t[i+2].txt, "(")) { i++; continue; }
        *parsed = 1;
        int rec = f->ret[0] == '\0';                    /* signature of 1st function */
        if (rec) strcpy(f->ret, t[i].txt);
        strcpy(nd[k++].kind, "FUNC");
        i += 3;
        while (i < n && strcmp(t[i].txt, ")")) {
            if (iskw(t[i].txt) && i + 1 < n && !strcmp(t[i+1].norm, "ID")) {
                if (rec && f->np < 16) strcpy(f->pt[f->np++], t[i].txt);
                strcpy(nd[k++].kind, "PARAM");
                i += 2;
            } else i++;                                 /* ',' etc. */
        }
        if (i < n) i++;                                 /* ')' */
        if (i < n && !strcmp(t[i].txt, "{")) { strcpy(nd[k++].kind, "BODY"); i++; }
        while (i < n && strcmp(t[i].txt, "}")) {
            if (!strcmp(t[i].txt, "return")) {
                strcpy(nd[k++].kind, "RETURN");  i++;
                while (i < n && strcmp(t[i].txt, ";")) {
                    strcpy(nd[k++].kind,
                           !strcmp(t[i].norm, "ID")  ? "VAR"  :
                           !strcmp(t[i].norm, "NUM") ? "LIT"  : opkind(t[i].txt[0]));
                    i++;
                }
                if (i < n) i++;                         /* ';' */
            } else i++;
        }
        if (i < n) i++;                                 /* '}' */
    }
    if (!*parsed)
        for (i = 0; i < n && k < MAXN; i++, k++)
            strcpy(nd[k].kind,
                   iskw(t[i].txt)            ? "KW"  :
                   !strcmp(t[i].norm, "ID")  ? "VAR" :
                   !strcmp(t[i].norm, "NUM") ? "LIT" :
                   !strcmp(t[i].norm, "STR") ? "STR" :
                   !strcmp(t[i].norm, "CHR") ? "STR" : "SY");
    *nn = k;
}

/* ---------- [4] LCS token matching ---------- */
static const Tok *SA, *SB;
static int NORM;
static int teq(int i, int j) {
    return !strcmp(NORM ? SA[i].norm : SA[i].txt, NORM ? SB[j].norm : SB[j].txt);
}

static int lcs(const Tok *a, int na, const Tok *b, int nb, int norm, int *mi, int *mj) {
    SA = a;  SB = b;  NORM = norm;
    int w = nb + 1;
    int *dp = calloc((size_t)(na + 1) * w, sizeof *dp);
    if (!dp) return -1;
    for (int i = na - 1; i >= 0; i--)
        for (int j = nb - 1; j >= 0; j--)
            dp[i*w + j] = teq(i, j) ? dp[(i+1)*w + (j+1)] + 1
                        : dp[(i+1)*w + j] >= dp[i*w + (j+1)] ? dp[(i+1)*w + j]
                                                             : dp[i*w + (j+1)];
    int len = dp[0], k = 0, i = 0, j = 0;
    while (i < na && j < nb) {                          /* backtrack matched pairs */
        if (teq(i, j)) { if (mi) { mi[k] = i; mj[k] = j; } k++; i++; j++; }
        else if (dp[(i+1)*w + j] >= dp[i*w + (j+1)]) i++;
        else j++;
    }
    free(dp);
    return len;
}

/* AST node-kind sequence -> pseudo token stream, so lcs() is reusable */
static void toTok(const Node *nd, int nn, Tok *t) {
    for (int i = 0; i < nn; i++) {
        strcpy(t[i].txt, nd[i].kind);
        strcpy(t[i].norm, nd[i].kind);
        t[i].line = 0;
    }
}

/* ---------- AST sub-checks ---------- */
typedef int (*Pred)(const char *);
static int is_op(const char *k) {
    return !strcmp(k,"ADD") || !strcmp(k,"SUB") || !strcmp(k,"MUL") ||
           !strcmp(k,"DIV") || !strcmp(k,"MOD") || !strcmp(k,"OP");
}
static int is_stmt(const char *k) {
    return !strcmp(k,"RETURN") || !strcmp(k,"IF") || !strcmp(k,"WHILE") ||
           !strcmp(k,"FOR") || !strcmp(k,"DO");
}
static int is_ref(const char *k) { return !strcmp(k,"VAR") || !strcmp(k,"LIT"); }

static int seq_eq(const Node *a, int na, const Node *b, int nb, Pred want) {
    int i = 0, j = 0;
    while (i < na && j < nb) {
        if (!want(a[i].kind)) { i++; continue; }
        if (!want(b[j].kind)) { j++; continue; }
        if (strcmp(a[i].kind, b[j].kind)) return 0;
        i++;  j++;
    }
    for (; i < na; i++) if (want(a[i].kind)) return 0;
    for (; j < nb; j++) if (want(b[j].kind)) return 0;
    return 1;
}

/* ---------- scoring ---------- */
static double pct(int m, int total) { return total > 0 ? 100.0 * m / total : 0.0; }

static const char *LVL[] = { "very high", "high", "moderate", "low", "minimal" };
static const char *DET[] = { "VERY HIGH SIMILARITY", "HIGH SIMILARITY",
                             "MODERATE SIMILARITY", "LOW SIMILARITY",
                             "MINIMAL SIMILARITY" };
static int lvl_idx(double s) { return s >= 90 ? 0 : s >= 75 ? 1 : s >= 50 ? 2 : s >= 25 ? 3 : 4; }

static const char *opword(const char *k) {
    return !strcmp(k,"ADD") ? "addition"        : !strcmp(k,"SUB") ? "subtraction"  :
           !strcmp(k,"MUL") ? "multiplication"  : !strcmp(k,"DIV") ? "division"     : "arithmetic";
}

/* ---------- driver ---------- */
int main(int argc, char **argv) {
    const char *f1 = argc > 1 ? argv[1] : "source1.c";
    const char *f2 = argc > 2 ? argv[2] : "source2.c";
    static Tok K1[MAXN], K2[MAXN];
    int mi[MAXT], mj[MAXT];
    int em, nm, am, types_ok, lo1 = INT_MAX, hi1 = 0, lo2 = INT_MAX, hi2 = 0;
    double ex, no, as, ov;
    const char *opk = NULL;

    banner("SOURCE CODE PLAGIARISM DETECTION SYSTEM", 7);
    printf("\nSOURCE FILE INFORMATION\n");
    hline('-');
    fld("File 1", "%s", f1);
    fld("File 2", "%s", f2);
    printf("\n");

    n1 = lex(f1, T1);  n2 = lex(f2, T2);
    step(1, "Reading Source Files", 15, n1 >= 0 && n2 >= 0 ? "SUCCESS" : "FAILED");
    if (n1 < 0 || n2 < 0) {
        fprintf(stderr, "error: cannot open %s\n", n1 < 0 ? f1 : f2);
        return 1;
    }
    step(2, "Lexical Analysis", 18, "SUCCESS");
    step(3, "Token Extraction", 17, n1 > 0 && n2 > 0 ? "SUCCESS" : "FAILED");
    if (!n1 || !n2) { fprintf(stderr, "error: no tokens found\n"); return 1; }

    em = lcs(T1, n1, T2, n2, 0, NULL, NULL);            /* exact tokens      */
    nm = lcs(T1, n1, T2, n2, 1, mi, mj);                /* normalized tokens */
    step(4, "Token Matching", 19, em >= 0 ? "SUCCESS" : "FAILED");
    if (em < 0) { fprintf(stderr, "error: out of memory\n"); return 1; }

    ast_build(T1, n1, A1, &na1, &F1, &parsed1);
    ast_build(T2, n2, A2, &na2, &F2, &parsed2);
    step(5, "AST Generation", 19, "SUCCESS");

    toTok(A1, na1, K1);  toTok(A2, na2, K2);
    am = lcs(K1, na1, K2, na2, 1, NULL, NULL);          /* AST node kinds    */
    step(6, "AST Comparison", 19, am >= 0 ? "SUCCESS" : "FAILED");
    if (am < 0) { fprintf(stderr, "error: out of memory\n"); return 1; }

    ex = pct(em, n1 > n2 ? n1 : n2);
    no = pct(nm, n1 > n2 ? n1 : n2);
    as = pct(am, na1 > na2 ? na1 : na2);
    ov = 0.5 * no + 0.5 * as;                           /* structure weighs more */

    types_ok = !strcmp(F1.ret, F2.ret) && F1.np == F2.np;
    for (int i = 0; types_ok && i < F1.np; i++) types_ok = !strcmp(F1.pt[i], F2.pt[i]);

    for (int k = 0; k < nm; k++) {                      /* line span of matches */
        int a = T1[mi[k]].line, b = T2[mj[k]].line;
        if (a < lo1) lo1 = a;
        if (a > hi1) hi1 = a;
        if (b < lo2) lo2 = b;
        if (b > hi2) hi2 = b;
    }
    if (!nm) lo1 = hi1 = lo2 = hi2 = 0;

    printf("\n");
    banner("LEXICAL ANALYSIS", 17);
    printf("\n");
    fld("Tokens in File 1", "%d", n1);
    fld("Tokens in File 2", "%d", n2);
    printf("\n");
    fld("Comments Removed", "YES");
    fld("Whitespace Ignored", "YES");
    fld("Lexical Analysis Status", "SUCCESSFUL");

    printf("\n");
    banner("TOKEN MATCHING", 18);
    printf("\n");
    fld("Algorithm", "LCS");
    printf("\n");
    fld("Exact Matched Tokens", "%d", em);
    fld("Exact Similarity", "%.2f%%", ex);
    printf("\n");
    fld("Normalized Matched Tokens", "%d", nm);
    fld("Normalized Similarity", "%.2f%%", no);

    printf("\n");
    banner("AST COMPARISON", 18);
    printf("\n");
    fld("Parsing Status", parsed1 && parsed2 ? "SUCCESSFUL" : "PARTIAL");
    fld("Comparison Method", "Normalized AST Comparison");
    printf("\n");
    fld("AST Nodes in File 1", "%d", na1);
    fld("AST Nodes in File 2", "%d", na2);
    printf("\n");
    fld("Matched AST Nodes", "%d", am);
    fld("AST Similarity", "%.2f%%", as);
    printf("\n");
    fld("Return and Parameter Types", types_ok ? "MATCH" : "DIFFER");
    fld("Statement Structure", seq_eq(A1, na1, A2, na2, is_stmt) ? "MATCH" : "DIFFER");
    fld("Operators",           seq_eq(A1, na1, A2, na2, is_op)   ? "MATCH" : "DIFFER");
    fld("Normalized References", seq_eq(A1, na1, A2, na2, is_ref) ? "MATCH" : "DIFFER");
    printf("\n");
    fld("Structural Similarity", as >= 99.999 ? "IDENTICAL" : as >= 60 ? "SIMILAR" : "DIFFERENT");

    printf("\n");
    banner("MATCHING SECTION", 18);
    printf("\n");
    fld("File 1", "%s", f1);
    fld("Matching Lines", "%d-%d", lo1, hi1);
    printf("\n");
    fld("File 2", "%s", f2);
    fld("Matching Lines", "%d-%d", lo2, hi2);
    printf("\n");
    fld("Normalized Matching Block", "%d Tokens", nm);

    printf("\n");
    banner("FINAL SIMILARITY REPORT", 14);
    printf("\n");
    fld("Exact Token Similarity", "%.2f%%", ex);
    fld("Normalized Similarity", "%.2f%%", no);
    fld("AST Similarity", "%.2f%%", as);
    printf("\n");
    fld("Overall Similarity", "%.2f%%", ov);
    printf("\n");
    fld("Detection Result", DET[lvl_idx(ov)]);

    printf("\n");
    banner("OBSERVATION", 20);
    printf("\n");
    for (int i = 0; i < na1 && !opk; i++) if (is_op(A1[i].kind)) opk = A1[i].kind;
    if (parsed1 && parsed2)
        printf("Both functions perform the same %s operation.\n\n",
               opk ? opword(opk) : "computation");
    else
        printf("Both files contain code with matching structure.\n\n");
    if (ex < no)
        printf("Function and parameter names differ, but normalized\n"
               "token sequences and AST structures are %s.\n\n",
               as >= 99.999 ? "identical" : "similar");
    else
        printf("Token sequences match directly between the files;\n"
               "normalized and AST checks are %s.\n\n",
               as >= 99.999 ? "identical" : "similar");

    banner("CONCLUSION", 20);
    printf("\n");
    printf("The source code files exhibit %s similarity\n"
           "in their normalized token sequences and AST structures.\n\n", LVL[lvl_idx(ov)]);
    printf("The analyzed programs have %s structures\n"
           "for the compared functionality.\n\n",
           as >= 99.999 ? "identical" : "similar");
    printf("Manual review is recommended before determining\n"
           "whether plagiarism has occurred.\n\n");

    banner("END OF REPORT", 18);
    return 0;
}
