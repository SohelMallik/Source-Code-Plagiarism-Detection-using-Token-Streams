# Source Code Plagiarism Detection System

A minimal C99 command-line tool that compares two C source files for structural and token-level similarity using lexical analysis, Longest Common Subsequence (LCS) matching, and a compact AST comparison.

## Project Structure

- `plagiarism_detector.c` — Complete implementation (lexer, LCS matcher, compact AST builder, and report generator).
- `source1.c` — Sample C file (default File 1 when no CLI arguments are provided).
- `source2.c` — Sample C file (default File 2 when no CLI arguments are provided).

## How It Works

The detector runs a 6-step pipeline and prints a structured similarity report:

1. **Reading Source Files** — Loads both C source files into memory (up to 64 KiB per file).
2. **Lexical Analysis** — Single-pass lexer that strips single-line (`//`) and block (`/* ... */`) comments, whitespace, and `#` preprocessor directives.
3. **Token Extraction** — Produces both an exact token stream and a normalized stream:
   - C keywords and operators/punctuation are kept as-is.
   - Identifiers are normalized to `ID`.
   - Numeric literals are normalized to `NUM`.
   - String and character literals are normalized to `STR` and `CHR`.
4. **Token Matching (LCS)** — Computes the Longest Common Subsequence on both the exact token stream and the normalized token stream, and tracks the matching line span in each file.
5. **AST Generation** — Builds a compact function-shape AST (`FUNC`, `PARAM`, `BODY`, `RETURN`, operator nodes `ADD`/`SUB`/`MUL`/`DIV`/`MOD`/`OP`, and operand nodes `VAR`/`LIT`). If no function definition pattern is matched, it falls back to generic per-token node kinds (`KW`, `VAR`, `LIT`, `STR`, `SY`).
6. **AST Comparison** — Compares the AST node-kind sequences using LCS and checks return/parameter type signatures, statement structure, operators, and normalized references.

## Scoring & Thresholds

- **Component Similarity**: $\text{matched} / \max(\text{count}_1, \text{count}_2) \times 100$
- **Overall Similarity**: $(\text{Normalized Similarity} + \text{AST Similarity}) / 2$

| Overall Score | Detection Result |
| :--- | :--- |
| `>= 90%` | `VERY HIGH SIMILARITY` |
| `>= 75%` | `HIGH SIMILARITY` |
| `>= 50%` | `MODERATE SIMILARITY` |
| `>= 25%` | `LOW SIMILARITY` |
| `< 25%` | `MINIMAL SIMILARITY` |

## Build & Usage

Compile with any C99-compatible compiler (e.g., `gcc`):

```bash
gcc -O2 -Wall -std=c99 -o plagiarism_detector plagiarism_detector.c
```

Run with two C source files:

```bash
./plagiarism_detector file1.c file2.c
```

On Windows:

```powershell
.\plagiarism_detector.exe file1.c file2.c
```

If no arguments are passed, the program defaults to comparing `source1.c` and `source2.c`.

## Limitations

- Single-pass lexer; `#` preprocessor lines are ignored rather than expanded.
- Compact AST focuses on function definitions containing `return` statements (with a generic token-node fallback otherwise) and records return/parameter types for the first function only (up to 16 parameters).
- Fixed limits per file: `65535` bytes read buffer, `1024` tokens (`MAXT`), `2048` AST nodes (`MAXN`), and `23` characters per token text.
