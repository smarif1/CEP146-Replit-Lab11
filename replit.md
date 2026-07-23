# CEP146-Replit-Lab11 — Expense Splitter

A Linux terminal C program that splits a bill equally among multiple people
and displays the results in a clean, bordered table.

## Files

| File | Purpose |
|---|---|
| `expense_splitter.c` | Main C source — all logic, prompts, and table rendering |
| `Makefile` | Build configuration |

## How to build and run

```bash
make                  # compiles with gcc, produces ./expense_splitter
./expense_splitter    # run the program
make clean            # remove the compiled binary
```

## What the program does

1. Prompts for a bill name (e.g. "Rent", "Groceries")
2. Asks how many people are splitting the bill (2 – 50)
3. Collects each person's name
4. Asks for the total dollar amount
5. Calculates an equal share and displays everyone's portion in a formatted table

## Compile flags

`-Wall -Wextra -Wpedantic -std=c11` — compiles cleanly with no warnings on gcc/Linux.

## User preferences

- Language: C (gcc, Linux terminal)
- Style: clear comments on every function, clean formatted output
