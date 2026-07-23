/*
 * expense_splitter.c
 *
 * A Linux terminal program that splits a bill among multiple people
 * (equally or by weighted percentages) and maintains a persistent
 * ledger of all past transactions.
 *
 * Features:
 *   - ANSI colour-coded terminal UI (green=headings, cyan=names,
 *     yellow=amounts, red=errors/unpaid, green=paid)
 *   - Box-drawing character table borders
 *   - Equal or weighted (percentage) bill splitting
 *   - Per-person payment tracking (mark who has paid)
 *   - Persistent ledger.txt with paid/unpaid status
 *   - Saved roommates list (roommates.txt)
 *   - Running totals summary across all sessions
 *
 * Files used:
 *   ledger.txt    — append-only log of every bill transaction
 *   roommates.txt — saved list of roommate names for quick re-use
 *
 * Compile with: make
 * Run with:     ./expense_splitter
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

/* ═══════════════════════════════════════════════════════════════════════
 * ANSI COLOUR CODES
 * ═══════════════════════════════════════════════════════════════════════ */

#define CLR_RESET    "\033[0m"
#define CLR_BOLD     "\033[1m"
#define CLR_DIM      "\033[2m"
#define CLR_RED      "\033[1;31m"   /* validation errors, unpaid amounts */
#define CLR_GREEN    "\033[1;32m"   /* headings, paid status              */
#define CLR_YELLOW   "\033[1;33m"   /* amounts owed                       */
#define CLR_CYAN     "\033[1;36m"   /* person names                       */
#define CLR_WHITE    "\033[1;37m"   /* table header labels                */

/* ═══════════════════════════════════════════════════════════════════════
 * BOX-DRAWING CHARACTER SETS
 * ═══════════════════════════════════════════════════════════════════════
 *
 * Heavy box for outer frame + header separator row:
 *   ╔═══╦═══╗   top
 *   ╠═══╬═══╣   mid (header/body divider)
 *   ╚═══╩═══╝   bottom
 *
 * Vertical separator inside data rows: ║
 * ═══════════════════════════════════════════════════════════════════════ */

#define BX_TL "╔"   /* top-left corner        */
#define BX_TM "╦"   /* top junction           */
#define BX_TR "╗"   /* top-right corner       */
#define BX_ML "╠"   /* mid-left junction      */
#define BX_MM "╬"   /* mid centre junction    */
#define BX_MR "╣"   /* mid-right junction     */
#define BX_BL "╚"   /* bottom-left corner     */
#define BX_BM "╩"   /* bottom junction        */
#define BX_BR "╝"   /* bottom-right corner    */
#define BX_HH "═"   /* heavy horizontal fill  */
#define BX_VV "║"   /* vertical separator     */

/* ═══════════════════════════════════════════════════════════════════════
 * CONSTANTS
 * ═══════════════════════════════════════════════════════════════════════ */

#define MAX_PEOPLE       50
#define MAX_NAME_LEN     64
#define MAX_SUMMARY     200    /* max unique names in running totals      */
#define PCT_TOLERANCE  0.01    /* rounding gap allowed when checking 100% */
#define PAID_TOLERANCE 0.005   /* treat as fully paid if still owe < this */

#define LEDGER_FILE    "ledger.txt"
#define ROOMMATES_FILE "roommates.txt"

/* Default column widths */
#define COL_NUM_WIDTH     4
#define COL_NAME_WIDTH   20
#define COL_PCT_WIDTH     8
#define COL_AMOUNT_WIDTH 12
#define COL_STATUS_WIDTH  6    /* "UNPAID" = 6 chars                      */

/* Split mode values */
#define SPLIT_EQUAL    1
#define SPLIT_WEIGHTED 2

/* ═══════════════════════════════════════════════════════════════════════
 * DATA STRUCTURES
 * ═══════════════════════════════════════════════════════════════════════ */

/*
 * PersonTotal
 *
 * Accumulates billing and payment totals for one person across all
 * ledger transactions.  Used by the running-totals summary.
 */
typedef struct {
    char   name[MAX_NAME_LEN];
    double total_billed;   /* sum of all amounts ever charged to this person */
    double total_paid;     /* sum of amounts from entries marked PAID        */
} PersonTotal;

/*
 * BorderType
 *
 * Selects which style of horizontal border row to draw.
 */
typedef enum { BORDER_TOP, BORDER_MID, BORDER_BOT } BorderType;

/* ═══════════════════════════════════════════════════════════════════════
 * BOX-DRAWING BORDER HELPER
 * ═══════════════════════════════════════════════════════════════════════ */

/*
 * print_box_border
 *
 * Prints one full horizontal border row for a table with ncols columns.
 * Each column's inner display width is given by widths[c]; 2 padding
 * spaces (one each side) are added automatically.
 *
 * Parameters:
 *   bt     — BORDER_TOP / BORDER_MID / BORDER_BOT
 *   widths — array of inner column widths (display chars, not bytes)
 *   ncols  — number of columns
 */
static void print_box_border(BorderType bt, const int *widths, int ncols)
{
    const char *lc, *mc, *rc;
    int c, i;

    switch (bt) {
        case BORDER_TOP: lc = BX_TL; mc = BX_TM; rc = BX_TR; break;
        case BORDER_MID: lc = BX_ML; mc = BX_MM; rc = BX_MR; break;
        case BORDER_BOT:
        default:         lc = BX_BL; mc = BX_BM; rc = BX_BR; break;
    }

    printf("%s", lc);
    for (c = 0; c < ncols; c++) {
        for (i = 0; i < widths[c] + 2; i++) printf(BX_HH);
        printf("%s", (c < ncols - 1) ? mc : rc);
    }
    printf("\n");
}

/* ═══════════════════════════════════════════════════════════════════════
 * RESULTS TABLE DISPLAY
 * ═══════════════════════════════════════════════════════════════════════ */

/*
 * print_results_table_equal
 *
 * Displays a box-drawing table for an equal split.
 *
 * When paid != NULL a "Status" column is appended and rows are coloured:
 *   PAID   — name and amount in green
 *   UNPAID — name in red, amount in yellow
 *
 * When paid == NULL (initial bill display) names are cyan, amounts yellow.
 *
 * Parameters:
 *   bill_name  — descriptive name of the bill
 *   names      — array of person name strings
 *   num_people — number of people
 *   share      — equal dollar amount per person
 *   total      — total bill amount
 *   paid       — paid[i] == 1 means person i has paid; NULL = not shown
 */
void print_results_table_equal(const char *bill_name,
                               char names[][MAX_NAME_LEN],
                               int num_people, double share, double total,
                               const int *paid)
{
    int i;
    int nw    = COL_NUM_WIDTH;
    int namew = COL_NAME_WIDTH;
    int amtw  = COL_AMOUNT_WIDTH;
    int sw    = COL_STATUS_WIDTH;
    int show_status = (paid != NULL) ? 1 : 0;

    /* Widen Name column to fit the longest name */
    for (i = 0; i < num_people; i++) {
        int len = (int)strlen(names[i]);
        if (len > namew) namew = len;
    }

    /* ── Summary header ──────────────────────────────────── */
    printf("\n");
    printf("  " CLR_GREEN "Bill:" CLR_RESET " %s\n", bill_name);
    printf("  " CLR_GREEN "Split:" CLR_RESET " Equal\n");
    printf("  " CLR_GREEN "Total:" CLR_RESET " " CLR_YELLOW "$%.2f" CLR_RESET
           "   " CLR_DIM "|" CLR_RESET "   People: %d"
           "   " CLR_DIM "|" CLR_RESET "   Each owes: " CLR_YELLOW "$%.2f" CLR_RESET "\n\n",
           total, num_people, share);

    /* ── Table borders & header ──────────────────────────── */
    if (show_status) {
        int w[] = {nw, namew, amtw, sw};
        print_box_border(BORDER_TOP, w, 4);
        printf(BX_VV " " CLR_WHITE "%-*s" CLR_RESET " " BX_VV
               " " CLR_WHITE "%-*s" CLR_RESET " " BX_VV
               " " CLR_WHITE "%-*s" CLR_RESET " " BX_VV
               " " CLR_WHITE "%-*s" CLR_RESET " " BX_VV "\n",
               nw, "#", namew, "Name", amtw, "Amount Owed", sw, "Status");
        print_box_border(BORDER_MID, w, 4);

        for (i = 0; i < num_people; i++) {
            int person_paid     = paid[i];
            const char *nc      = person_paid ? CLR_GREEN : CLR_RED;
            const char *ac      = person_paid ? CLR_GREEN : CLR_YELLOW;
            const char *status  = person_paid ? "PAID" : "UNPAID";

            printf(BX_VV " %-*d " BX_VV
                   " %s%-*s" CLR_RESET " " BX_VV
                   " %s$%*.2f" CLR_RESET " " BX_VV
                   " %s%-*s" CLR_RESET " " BX_VV "\n",
                   nw,       i + 1,
                   nc, namew, names[i],
                   ac, amtw - 1, share,
                   nc, sw, status);
        }
        print_box_border(BORDER_BOT, w, 4);

    } else {
        int w[] = {nw, namew, amtw};
        print_box_border(BORDER_TOP, w, 3);
        printf(BX_VV " " CLR_WHITE "%-*s" CLR_RESET " " BX_VV
               " " CLR_WHITE "%-*s" CLR_RESET " " BX_VV
               " " CLR_WHITE "%-*s" CLR_RESET " " BX_VV "\n",
               nw, "#", namew, "Name", amtw, "Amount Owed");
        print_box_border(BORDER_MID, w, 3);

        for (i = 0; i < num_people; i++) {
            printf(BX_VV " %-*d " BX_VV
                   " " CLR_CYAN "%-*s" CLR_RESET " " BX_VV
                   " " CLR_YELLOW "$%*.2f" CLR_RESET " " BX_VV "\n",
                   nw,       i + 1,
                   namew,    names[i],
                   amtw - 1, share);
        }
        print_box_border(BORDER_BOT, w, 3);
    }
    printf("\n");
}

/*
 * print_results_table_weighted
 *
 * Displays a box-drawing table for a weighted split.
 *
 * When paid != NULL a "Status" column is appended and rows are coloured
 * by payment status (same scheme as print_results_table_equal).
 *
 * Parameters:
 *   bill_name   — descriptive name of the bill
 *   names       — array of person name strings
 *   num_people  — number of people
 *   percentages — each person's percentage share (sums to 100)
 *   amounts     — pre-calculated dollar amount per person
 *   total       — total bill amount
 *   paid        — paid[i] == 1 means person i has paid; NULL = not shown
 */
void print_results_table_weighted(const char *bill_name,
                                  char names[][MAX_NAME_LEN],
                                  int num_people,
                                  double percentages[],
                                  double amounts[],
                                  double total,
                                  const int *paid)
{
    int i;
    int nw    = COL_NUM_WIDTH;
    int namew = COL_NAME_WIDTH;
    int pctw  = COL_PCT_WIDTH;
    int amtw  = COL_AMOUNT_WIDTH;
    int sw    = COL_STATUS_WIDTH;
    int show_status = (paid != NULL) ? 1 : 0;

    for (i = 0; i < num_people; i++) {
        int len = (int)strlen(names[i]);
        if (len > namew) namew = len;
    }

    /* ── Summary header ──────────────────────────────────── */
    printf("\n");
    printf("  " CLR_GREEN "Bill:" CLR_RESET " %s\n", bill_name);
    printf("  " CLR_GREEN "Split:" CLR_RESET " Weighted\n");
    printf("  " CLR_GREEN "Total:" CLR_RESET " " CLR_YELLOW "$%.2f" CLR_RESET
           "   " CLR_DIM "|" CLR_RESET "   People: %d\n\n",
           total, num_people);

    /* ── Table borders & header ──────────────────────────── */
    if (show_status) {
        int w[] = {nw, namew, pctw, amtw, sw};
        print_box_border(BORDER_TOP, w, 5);
        printf(BX_VV " " CLR_WHITE "%-*s" CLR_RESET " " BX_VV
               " " CLR_WHITE "%-*s" CLR_RESET " " BX_VV
               " " CLR_WHITE "%-*s" CLR_RESET " " BX_VV
               " " CLR_WHITE "%-*s" CLR_RESET " " BX_VV
               " " CLR_WHITE "%-*s" CLR_RESET " " BX_VV "\n",
               nw, "#", namew, "Name", pctw, "Share %",
               amtw, "Amount Owed", sw, "Status");
        print_box_border(BORDER_MID, w, 5);

        for (i = 0; i < num_people; i++) {
            char pct_str[16];
            int person_paid    = paid[i];
            const char *nc     = person_paid ? CLR_GREEN : CLR_RED;
            const char *ac     = person_paid ? CLR_GREEN : CLR_YELLOW;
            const char *status = person_paid ? "PAID" : "UNPAID";

            snprintf(pct_str, sizeof(pct_str), "%.2f%%", percentages[i]);

            printf(BX_VV " %-*d " BX_VV
                   " %s%-*s" CLR_RESET " " BX_VV
                   " %s%*s" CLR_RESET " " BX_VV
                   " %s$%*.2f" CLR_RESET " " BX_VV
                   " %s%-*s" CLR_RESET " " BX_VV "\n",
                   nw,        i + 1,
                   nc, namew, names[i],
                   nc, pctw,  pct_str,
                   ac, amtw - 1, amounts[i],
                   nc, sw,    status);
        }
        print_box_border(BORDER_BOT, w, 5);

    } else {
        int w[] = {nw, namew, pctw, amtw};
        print_box_border(BORDER_TOP, w, 4);
        printf(BX_VV " " CLR_WHITE "%-*s" CLR_RESET " " BX_VV
               " " CLR_WHITE "%-*s" CLR_RESET " " BX_VV
               " " CLR_WHITE "%-*s" CLR_RESET " " BX_VV
               " " CLR_WHITE "%-*s" CLR_RESET " " BX_VV "\n",
               nw, "#", namew, "Name", pctw, "Share %", amtw, "Amount Owed");
        print_box_border(BORDER_MID, w, 4);

        for (i = 0; i < num_people; i++) {
            char pct_str[16];
            snprintf(pct_str, sizeof(pct_str), "%.2f%%", percentages[i]);

            printf(BX_VV " %-*d " BX_VV
                   " " CLR_CYAN "%-*s" CLR_RESET " " BX_VV
                   " " CLR_CYAN "%*s" CLR_RESET " " BX_VV
                   " " CLR_YELLOW "$%*.2f" CLR_RESET " " BX_VV "\n",
                   nw,       i + 1,
                   namew,    names[i],
                   pctw,     pct_str,
                   amtw - 1, amounts[i]);
        }
        print_box_border(BORDER_BOT, w, 4);
    }
    printf("\n");
}

/* ═══════════════════════════════════════════════════════════════════════
 * INPUT HELPERS
 * ═══════════════════════════════════════════════════════════════════════ */

/*
 * read_line
 *
 * Reads one line from stdin into buffer (up to size bytes), stripping
 * the trailing newline.  Returns 1 on success, 0 on EOF or error.
 */
int read_line(char *buffer, int size)
{
    if (fgets(buffer, size, stdin) == NULL)
        return 0;
    buffer[strcspn(buffer, "\n")] = '\0';
    return 1;
}

/*
 * ask_yes_no
 *
 * Displays a prompt and loops until the user types 'y' or 'n'.
 * Invalid input is printed in red.  Returns 1 for yes, 0 for no.
 */
static int ask_yes_no(const char *prompt)
{
    char buf[8];
    for (;;) {
        printf("%s (y/n): ", prompt);
        if (!read_line(buf, sizeof(buf))) return 0;
        if (buf[0] == 'y' || buf[0] == 'Y') return 1;
        if (buf[0] == 'n' || buf[0] == 'N') return 0;
        printf(CLR_RED "  Please enter y or n." CLR_RESET "\n");
    }
}

/*
 * collect_percentages
 *
 * Prompts each person for their percentage share and validates that they
 * sum to 100 (±PCT_TOLERANCE).  Re-prompts the whole group on failure.
 * Validation errors are printed in red.
 *
 * Parameters:
 *   names       — array of person name strings
 *   num_people  — number of people
 *   percentages — output array filled with each person's percentage
 */
void collect_percentages(char names[][MAX_NAME_LEN],
                         int num_people,
                         double percentages[])
{
    char   input_buf[128];
    double total_pct;
    int    i;

    do {
        total_pct = 0.0;
        printf("\nEnter each person's percentage share "
               CLR_DIM "(numbers only, e.g. 60 for 60%%)" CLR_RESET ":\n");

        for (i = 0; i < num_people; i++) {
            double pct = -1.0;
            do {
                printf("  " CLR_CYAN "%s" CLR_RESET "'s share (%%): ", names[i]);
                if (!read_line(input_buf, sizeof(input_buf))) {
                    fprintf(stderr, CLR_RED "Error reading input." CLR_RESET "\n");
                    exit(EXIT_FAILURE);
                }
                pct = atof(input_buf);
                if (pct <= 0.0)
                    printf(CLR_RED "  Please enter a positive percentage." CLR_RESET "\n");
            } while (pct <= 0.0);

            percentages[i] = pct;
            total_pct += pct;
        }

        if (fabs(total_pct - 100.0) > PCT_TOLERANCE) {
            printf(CLR_RED
                   "\n  Warning: percentages sum to %.2f%%, but must equal 100%%.\n"
                   "  Please re-enter all percentages."
                   CLR_RESET "\n",
                   total_pct);
        }
    } while (fabs(total_pct - 100.0) > PCT_TOLERANCE);
}

/*
 * collect_payment_status
 *
 * After a bill result table has been shown, asks the user to mark which
 * people have already paid.  The user enters space- or comma-separated
 * row numbers (1-based), or presses Enter to skip.
 *
 * Parameters:
 *   names      — array of person name strings (for confirmation messages)
 *   num_people — number of people
 *   paid       — output: paid[i] = 1 if person i has paid, 0 otherwise
 */
static void collect_payment_status(char names[][MAX_NAME_LEN],
                                   int num_people,
                                   int paid[])
{
    char buf[256];
    char *tok;
    int   i;

    /* Default: everyone unpaid */
    for (i = 0; i < num_people; i++) paid[i] = 0;

    printf(CLR_GREEN "Mark who has paid?" CLR_RESET
           " Enter row numbers separated by spaces or commas\n"
           CLR_DIM "(e.g. 1 3), or press Enter to skip: " CLR_RESET);

    if (!read_line(buf, sizeof(buf))) return;
    if (buf[0] == '\0') {
        printf(CLR_DIM "  No payments marked.\n" CLR_RESET "\n");
        return;
    }

    tok = strtok(buf, " ,");
    while (tok != NULL) {
        int n = atoi(tok);
        if (n >= 1 && n <= num_people) {
            paid[n - 1] = 1;
            printf("  " CLR_GREEN "✓ %s marked as paid." CLR_RESET "\n",
                   names[n - 1]);
        } else if (n != 0) {
            printf(CLR_RED "  %d is out of range (1–%d), skipped."
                   CLR_RESET "\n", n, num_people);
        }
        tok = strtok(NULL, " ,");
    }
    printf("\n");
}

/* ═══════════════════════════════════════════════════════════════════════
 * ROOMMATES FILE  (roommates.txt)
 * ═══════════════════════════════════════════════════════════════════════ */

/*
 * save_roommates
 *
 * Writes the current name list to roommates.txt, one name per line,
 * overwriting any previous file.
 */
static void save_roommates(char names[][MAX_NAME_LEN], int num_people)
{
    FILE *fp = fopen(ROOMMATES_FILE, "w");
    int   i;
    if (!fp) {
        printf(CLR_RED "  Warning: could not save roommates to %s."
               CLR_RESET "\n", ROOMMATES_FILE);
        return;
    }
    for (i = 0; i < num_people; i++)
        fprintf(fp, "%s\n", names[i]);
    fclose(fp);
    printf(CLR_GREEN "  Roommates saved to %s." CLR_RESET "\n", ROOMMATES_FILE);
}

/*
 * load_roommates
 *
 * Reads names from roommates.txt into the names array (up to MAX_PEOPLE).
 * Returns 1 if at least one name was loaded, 0 otherwise.
 */
static int load_roommates(char names[][MAX_NAME_LEN], int *num_people)
{
    FILE *fp = fopen(ROOMMATES_FILE, "r");
    char  line[MAX_NAME_LEN + 2];

    if (!fp) return 0;

    *num_people = 0;
    while (*num_people < MAX_PEOPLE && fgets(line, sizeof(line), fp)) {
        line[strcspn(line, "\n")] = '\0';
        if (line[0] == '\0') continue;
        strncpy(names[*num_people], line, MAX_NAME_LEN - 1);
        names[*num_people][MAX_NAME_LEN - 1] = '\0';
        (*num_people)++;
    }
    fclose(fp);
    return (*num_people > 0) ? 1 : 0;
}

/*
 * handle_roommates
 *
 * Manages the roommate setup at program startup:
 *   - If roommates.txt exists: show names and ask whether to load them.
 *   - Otherwise: prompt for names, then offer to save for next time.
 *
 * After returning, names[] and *num_people are fully populated.
 */
static void handle_roommates(char names[][MAX_NAME_LEN], int *num_people)
{
    char saved_names[MAX_PEOPLE][MAX_NAME_LEN];
    int  saved_count = 0;
    int  use_saved   = 0;
    char input_buf[128];
    int  i;

    if (load_roommates(saved_names, &saved_count)) {
        printf(CLR_GREEN "Saved roommates found:" CLR_RESET " ");
        for (i = 0; i < saved_count; i++) {
            printf(CLR_CYAN "%s" CLR_RESET, saved_names[i]);
            if (i < saved_count - 1) printf(", ");
        }
        printf("\n");
        use_saved = ask_yes_no("Load saved roommates?");
    }

    if (use_saved) {
        *num_people = saved_count;
        for (i = 0; i < saved_count; i++) {
            strncpy(names[i], saved_names[i], MAX_NAME_LEN - 1);
            names[i][MAX_NAME_LEN - 1] = '\0';
        }
        printf(CLR_GREEN "  Loaded %d roommates." CLR_RESET "\n", *num_people);

    } else {
        do {
            printf("How many people are splitting the bill? ");
            if (!read_line(input_buf, sizeof(input_buf))) {
                fprintf(stderr, CLR_RED "Error reading input." CLR_RESET "\n");
                exit(EXIT_FAILURE);
            }
            *num_people = atoi(input_buf);
            if (*num_people < 2 || *num_people > MAX_PEOPLE)
                printf(CLR_RED "  Please enter a number between 2 and %d."
                       CLR_RESET "\n", MAX_PEOPLE);
        } while (*num_people < 2 || *num_people > MAX_PEOPLE);

        printf("\nEnter each person's name:\n");
        for (i = 0; i < *num_people; i++) {
            printf("  " CLR_CYAN "Person %d:" CLR_RESET " ", i + 1);
            if (!read_line(names[i], MAX_NAME_LEN) || names[i][0] == '\0')
                snprintf(names[i], MAX_NAME_LEN, "Person %d", i + 1);
        }

        if (ask_yes_no("Save these names as roommates for future sessions?"))
            save_roommates(names, *num_people);
    }
}

/* ═══════════════════════════════════════════════════════════════════════
 * LEDGER FILE  (ledger.txt)
 * ═══════════════════════════════════════════════════════════════════════
 *
 * One transaction block per bill (human-readable plain text):
 *
 *   TRANSACTION
 *   DATETIME=2026-07-23 20:30:15
 *   BILL=Rent
 *   SPLIT=Equal
 *   TOTAL=900.00
 *   PERSON=Alice|33.33|300.00|PAID
 *   PERSON=Bob|33.33|300.00|UNPAID
 *   PERSON=Carol|33.33|300.00|UNPAID
 *   END
 *
 * PERSON fields: name | percentage | dollar amount | PAID or UNPAID
 * (missing 4th field treated as UNPAID for backward compatibility)
 * ═══════════════════════════════════════════════════════════════════════ */

/*
 * get_timestamp
 *
 * Fills buf with the current local date/time as "YYYY-MM-DD HH:MM:SS".
 */
static void get_timestamp(char *buf, int size)
{
    time_t     now = time(NULL);
    struct tm *t   = localtime(&now);
    if (t)
        strftime(buf, (size_t)size, "%Y-%m-%d %H:%M:%S", t);
    else
        strncpy(buf, "unknown", (size_t)size - 1);
}

/*
 * append_ledger
 *
 * Appends one transaction block to ledger.txt including per-person
 * paid/unpaid status.
 *
 * Parameters:
 *   bill_name   — name of the bill
 *   names       — array of person name strings
 *   num_people  — number of people
 *   split_mode  — SPLIT_EQUAL or SPLIT_WEIGHTED
 *   percentages — each person's percentage (used for weighted; for equal
 *                 the stored value is 100/num_people)
 *   amounts     — each person's dollar amount
 *   total       — total bill amount
 *   paid        — paid[i] == 1 means person i has paid
 */
static void append_ledger(const char *bill_name,
                          char names[][MAX_NAME_LEN],
                          int num_people,
                          int split_mode,
                          double percentages[],
                          double amounts[],
                          double total,
                          const int *paid)
{
    FILE *fp = fopen(LEDGER_FILE, "a");
    char  ts[32];
    int   i;

    if (!fp) {
        printf(CLR_RED "  Warning: could not write to %s." CLR_RESET "\n",
               LEDGER_FILE);
        return;
    }

    get_timestamp(ts, sizeof(ts));

    fprintf(fp, "TRANSACTION\n");
    fprintf(fp, "DATETIME=%s\n", ts);
    fprintf(fp, "BILL=%s\n", bill_name);
    fprintf(fp, "SPLIT=%s\n", (split_mode == SPLIT_EQUAL) ? "Equal" : "Weighted");
    fprintf(fp, "TOTAL=%.2f\n", total);

    for (i = 0; i < num_people; i++) {
        double pct = (split_mode == SPLIT_EQUAL)
                     ? (100.0 / (double)num_people)
                     : percentages[i];
        fprintf(fp, "PERSON=%s|%.2f|%.2f|%s\n",
                names[i], pct, amounts[i],
                paid[i] ? "PAID" : "UNPAID");
    }

    fprintf(fp, "END\n\n");
    fclose(fp);
    printf(CLR_GREEN "  Transaction saved to %s." CLR_RESET "\n", LEDGER_FILE);
}

/*
 * parse_person_line
 *
 * Parses a "name|pct|amount|STATUS" string (the part after "PERSON=").
 * Writes into the output pointers.  The status field is optional;
 * missing = UNPAID.
 *
 * Returns 1 on success, 0 if the line is malformed.
 */
static int parse_person_line(char *rest,
                             char name_out[MAX_NAME_LEN],
                             double *pct_out,
                             double *amt_out,
                             int    *paid_out)
{
    char *pipe1 = strchr(rest, '|');
    char *pipe2;
    char *pipe3;
    int   namelen;

    if (!pipe1) return 0;
    pipe2 = strchr(pipe1 + 1, '|');
    if (!pipe2) return 0;

    namelen = (int)(pipe1 - rest);
    if (namelen >= MAX_NAME_LEN) namelen = MAX_NAME_LEN - 1;
    strncpy(name_out, rest, (size_t)namelen);
    name_out[namelen] = '\0';

    *pct_out  = atof(pipe1 + 1);
    *amt_out  = atof(pipe2 + 1);

    pipe3     = strchr(pipe2 + 1, '|');
    *paid_out = (pipe3 && strcmp(pipe3 + 1, "PAID") == 0) ? 1 : 0;

    return 1;
}

/*
 * display_running_summary
 *
 * Parses ledger.txt, accumulates per-person billed and paid totals,
 * then displays a 4-column coloured table showing who still owes money.
 *
 * Rows where "still owes" ≈ 0 are shown in green (fully paid).
 * Rows with an outstanding balance are shown in red.
 *
 * Called automatically at startup if the ledger file exists.
 */
static void display_running_summary(void)
{
    FILE       *fp = fopen(LEDGER_FILE, "r");
    PersonTotal totals[MAX_SUMMARY];
    int         count = 0;
    char        line[256];

    if (!fp) return;

    /* Accumulate per-person totals from all PERSON= lines */
    while (fgets(line, sizeof(line), fp)) {
        char   name[MAX_NAME_LEN];
        double pct, amount;
        int    person_paid;
        int    j;
        int    found;

        line[strcspn(line, "\n")] = '\0';
        if (strncmp(line, "PERSON=", 7) != 0) continue;

        if (!parse_person_line(line + 7, name, &pct, &amount, &person_paid))
            continue;
        (void)pct;   /* percentage not needed for totals */

        found = 0;
        for (j = 0; j < count; j++) {
            if (strcmp(totals[j].name, name) == 0) {
                totals[j].total_billed += amount;
                if (person_paid) totals[j].total_paid += amount;
                found = 1;
                break;
            }
        }
        if (!found && count < MAX_SUMMARY) {
            strncpy(totals[count].name, name, MAX_NAME_LEN - 1);
            totals[count].name[MAX_NAME_LEN - 1] = '\0';
            totals[count].total_billed = amount;
            totals[count].total_paid   = person_paid ? amount : 0.0;
            count++;
        }
    }
    fclose(fp);

    if (count == 0) return;

    /* Column widths */
    int namew  = COL_NAME_WIDTH;
    int billed = COL_AMOUNT_WIDTH;   /* "Total Billed" */
    int paid_w = COL_AMOUNT_WIDTH;   /* "Paid"         */
    int owes_w = COL_AMOUNT_WIDTH;   /* "Still Owes"   */
    int i;

    for (i = 0; i < count; i++) {
        int len = (int)strlen(totals[i].name);
        if (len > namew) namew = len;
    }

    printf(CLR_GREEN "=== Running Totals (all sessions) ===" CLR_RESET "\n\n");

    {
        int w[] = {namew, billed, paid_w, owes_w};
        print_box_border(BORDER_TOP, w, 4);
        printf(BX_VV " " CLR_WHITE "%-*s" CLR_RESET " " BX_VV
               " " CLR_WHITE "%-*s" CLR_RESET " " BX_VV
               " " CLR_WHITE "%-*s" CLR_RESET " " BX_VV
               " " CLR_WHITE "%-*s" CLR_RESET " " BX_VV "\n",
               namew, "Name",
               billed, "Total Billed",
               paid_w, "Paid",
               owes_w, "Still Owes");
        print_box_border(BORDER_MID, w, 4);

        for (i = 0; i < count; i++) {
            double still = totals[i].total_billed - totals[i].total_paid;
            int    fully = (still < PAID_TOLERANCE) ? 1 : 0;
            const char *nc = fully ? CLR_GREEN : CLR_RED;
            const char *ac = fully ? CLR_GREEN : CLR_YELLOW;

            printf(BX_VV " %s%-*s" CLR_RESET " " BX_VV
                   " " CLR_YELLOW "$%*.2f" CLR_RESET " " BX_VV
                   " " CLR_GREEN  "$%*.2f" CLR_RESET " " BX_VV
                   " %s$%*.2f" CLR_RESET " " BX_VV "\n",
                   nc,  namew, totals[i].name,
                   billed - 1, totals[i].total_billed,
                   paid_w - 1, totals[i].total_paid,
                   ac,  owes_w - 1, (still < 0.0 ? 0.0 : still));
        }
        print_box_border(BORDER_BOT, w, 4);
    }
    printf("\n");
}

/*
 * display_full_ledger
 *
 * Reads ledger.txt and pretty-prints every transaction with its date,
 * bill details, and a coloured per-person breakdown table showing
 * paid (green) and unpaid (red/yellow) rows.
 */
static void display_full_ledger(void)
{
    FILE  *fp = fopen(LEDGER_FILE, "r");
    char   dt[32]                    = {0};
    char   bill[MAX_NAME_LEN]        = {0};
    char   split_type[16]            = {0};
    double total                     = 0.0;
    char   p_names[MAX_PEOPLE][MAX_NAME_LEN];
    double p_pcts[MAX_PEOPLE];
    double p_amts[MAX_PEOPLE];
    int    p_paid[MAX_PEOPLE];
    int    num_p    = 0;
    int    tx_count = 0;
    int    in_tx    = 0;
    char   line[256];

    if (!fp) {
        printf(CLR_RED "  No ledger history found." CLR_RESET "\n\n");
        return;
    }

    while (fgets(line, sizeof(line), fp)) {
        line[strcspn(line, "\n")] = '\0';

        if (strcmp(line, "TRANSACTION") == 0) {
            in_tx = 1;
            num_p = 0;
            dt[0] = bill[0] = split_type[0] = '\0';
            total = 0.0;

        } else if (strcmp(line, "END") == 0 && in_tx) {
            tx_count++;
            printf(CLR_GREEN "─────────────────────────────────────────\n"
                   CLR_RESET);
            printf(CLR_GREEN "Transaction #%d" CLR_RESET "  —  "
                   CLR_DIM "%s" CLR_RESET "\n", tx_count, dt);
            printf(CLR_GREEN "─────────────────────────────────────────\n"
                   CLR_RESET);

            if (strcmp(split_type, "Equal") == 0) {
                double share = (num_p > 0) ? total / (double)num_p : 0.0;
                print_results_table_equal(bill, p_names, num_p, share, total,
                                          p_paid);
            } else {
                print_results_table_weighted(bill, p_names, num_p,
                                             p_pcts, p_amts, total, p_paid);
            }
            in_tx = 0;

        } else if (in_tx) {
            if (strncmp(line, "DATETIME=", 9) == 0) {
                strncpy(dt, line + 9, sizeof(dt) - 1);

            } else if (strncmp(line, "BILL=", 5) == 0) {
                strncpy(bill, line + 5, MAX_NAME_LEN - 1);

            } else if (strncmp(line, "SPLIT=", 6) == 0) {
                strncpy(split_type, line + 6, sizeof(split_type) - 1);

            } else if (strncmp(line, "TOTAL=", 6) == 0) {
                total = atof(line + 6);

            } else if (strncmp(line, "PERSON=", 7) == 0 && num_p < MAX_PEOPLE) {
                double pct, amt;
                int    paidval;
                if (parse_person_line(line + 7, p_names[num_p],
                                      &pct, &amt, &paidval)) {
                    p_pcts[num_p] = pct;
                    p_amts[num_p] = amt;
                    p_paid[num_p] = paidval;
                    num_p++;
                }
            }
        }
    }
    fclose(fp);

    if (tx_count == 0)
        printf(CLR_DIM "  Ledger is empty." CLR_RESET "\n");

    printf("\n");
}

/*
 * clear_ledger
 *
 * Asks for confirmation then deletes ledger.txt.
 * Optionally also deletes roommates.txt.
 */
static void clear_ledger(void)
{
    if (!ask_yes_no(CLR_RED "Are you sure you want to clear the entire ledger?" CLR_RESET)) {
        printf(CLR_DIM "  Clear cancelled." CLR_RESET "\n\n");
        return;
    }

    if (remove(LEDGER_FILE) == 0)
        printf(CLR_GREEN "  %s has been deleted." CLR_RESET "\n", LEDGER_FILE);
    else
        printf(CLR_RED "  Could not delete %s (it may not exist)."
               CLR_RESET "\n", LEDGER_FILE);

    if (ask_yes_no("Also clear saved roommates?")) {
        if (remove(ROOMMATES_FILE) == 0)
            printf(CLR_GREEN "  %s has been deleted." CLR_RESET "\n",
                   ROOMMATES_FILE);
        else
            printf(CLR_RED "  Could not delete %s (it may not exist)."
                   CLR_RESET "\n", ROOMMATES_FILE);
    }
    printf("\n");
}

/* ═══════════════════════════════════════════════════════════════════════
 * BILL ENTRY FLOW
 * ═══════════════════════════════════════════════════════════════════════ */

/*
 * add_new_bill
 *
 * Full bill-entry flow:
 *   1. Collect bill name, split mode, percentages (if weighted), total
 *   2. Display the results table (no payment colours yet)
 *   3. Let the user mark who has paid
 *   4. Re-display the table with green/red payment colouring
 *   5. Append the transaction to the ledger
 *
 * Parameters:
 *   names      — array of person name strings (already populated)
 *   num_people — number of people in the split
 */
static void add_new_bill(char names[][MAX_NAME_LEN], int num_people)
{
    char   bill_name[MAX_NAME_LEN];
    double percentages[MAX_PEOPLE];
    double amounts[MAX_PEOPLE];
    int    paid[MAX_PEOPLE];
    int    split_mode = 0;
    double total      = 0.0;
    char   input_buf[128];
    int    i;

    /* ── Bill name ──────────────────────────────────────────── */
    printf("\nEnter the " CLR_GREEN "bill name" CLR_RESET
           " (e.g. Rent, Groceries): ");
    if (!read_line(bill_name, sizeof(bill_name)) || bill_name[0] == '\0') {
        printf(CLR_RED "  Bill name cannot be empty. Returning to menu."
               CLR_RESET "\n\n");
        return;
    }

    /* ── Split mode ─────────────────────────────────────────── */
    do {
        printf("Split mode — enter " CLR_CYAN "1" CLR_RESET " for equal split, "
               CLR_CYAN "2" CLR_RESET " for weighted split: ");
        if (!read_line(input_buf, sizeof(input_buf))) {
            fprintf(stderr, CLR_RED "Error reading input." CLR_RESET "\n");
            exit(EXIT_FAILURE);
        }
        split_mode = atoi(input_buf);
        if (split_mode != SPLIT_EQUAL && split_mode != SPLIT_WEIGHTED)
            printf(CLR_RED "  Please enter 1 (equal) or 2 (weighted)."
                   CLR_RESET "\n");
    } while (split_mode != SPLIT_EQUAL && split_mode != SPLIT_WEIGHTED);

    /* ── Weighted percentages (if needed) ───────────────────── */
    if (split_mode == SPLIT_WEIGHTED)
        collect_percentages(names, num_people, percentages);

    /* ── Total bill amount ──────────────────────────────────── */
    do {
        printf("\nEnter the total bill amount ($): ");
        if (!read_line(input_buf, sizeof(input_buf))) {
            fprintf(stderr, CLR_RED "Error reading input." CLR_RESET "\n");
            exit(EXIT_FAILURE);
        }
        total = atof(input_buf);
        if (total <= 0.0)
            printf(CLR_RED "  Please enter a positive dollar amount."
                   CLR_RESET "\n");
    } while (total <= 0.0);

    /* ── Calculate amounts ──────────────────────────────────── */
    for (i = 0; i < num_people; i++) {
        amounts[i] = (split_mode == SPLIT_EQUAL)
                     ? total / (double)num_people
                     : total * (percentages[i] / 100.0);
    }

    /* ── Display initial results (no payment status yet) ─────── */
    if (split_mode == SPLIT_EQUAL)
        print_results_table_equal(bill_name, names, num_people,
                                  amounts[0], total, NULL);
    else
        print_results_table_weighted(bill_name, names, num_people,
                                     percentages, amounts, total, NULL);

    /* ── Collect payment status ─────────────────────────────── */
    collect_payment_status(names, num_people, paid);

    /* ── Re-display with payment colouring ──────────────────── */
    printf(CLR_GREEN "Payment summary:" CLR_RESET "\n");
    if (split_mode == SPLIT_EQUAL)
        print_results_table_equal(bill_name, names, num_people,
                                  amounts[0], total, paid);
    else
        print_results_table_weighted(bill_name, names, num_people,
                                     percentages, amounts, total, paid);

    /* ── Save to ledger ─────────────────────────────────────── */
    append_ledger(bill_name, names, num_people, split_mode,
                  percentages, amounts, total, paid);
    printf("\n");
}

/* ═══════════════════════════════════════════════════════════════════════
 * STARTUP BANNER
 * ═══════════════════════════════════════════════════════════════════════ */

/*
 * print_banner
 *
 * Displays a coloured title banner at program startup using box-drawing
 * characters.  The inner width is fixed at 50 display columns.
 */
static void print_banner(void)
{
    /* Inner width = 50; each ═ is 1 display column */
    printf(CLR_GREEN
           "╔══════════════════════════════════════════════════╗\n"
           "║                                                  ║\n"
           "║           E X P E N S E   S P L I T T E R       ║\n"
           "║                                                  ║\n"
           CLR_RESET
           CLR_DIM
           "║   Split bills equally or by custom weights       ║\n"
           "║   Track who's paid · Save history across runs   ║\n"
           CLR_RESET
           CLR_GREEN
           "║                                                  ║\n"
           "╚══════════════════════════════════════════════════╝\n"
           CLR_RESET "\n");
}

/* ═══════════════════════════════════════════════════════════════════════
 * MAIN — menu-driven entry point
 * ═══════════════════════════════════════════════════════════════════════ */

int main(void)
{
    char names[MAX_PEOPLE][MAX_NAME_LEN];
    int  num_people = 0;
    char input_buf[8];
    int  choice;

    /* ── Startup banner ─────────────────────────────────────── */
    print_banner();

    /* ── Roommate setup ─────────────────────────────────────── */
    handle_roommates(names, &num_people);
    printf("\n");

    /* ── Running totals (auto-shown if ledger exists) ───────── */
    display_running_summary();

    /* ── Main menu loop ─────────────────────────────────────── */
    for (;;) {
        printf(CLR_GREEN
               "┌─────────────────────────────┐\n"
               "│" CLR_WHITE CLR_BOLD "           Main Menu         " CLR_RESET CLR_GREEN "│\n"
               "├─────────────────────────────┤\n"
               CLR_RESET
               "│  " CLR_CYAN "1." CLR_RESET " Add a new bill          │\n"
               "│  " CLR_CYAN "2." CLR_RESET " View ledger history     │\n"
               "│  " CLR_CYAN "3." CLR_RESET " View running totals     │\n"
               "│  " CLR_CYAN "4." CLR_RESET " Clear ledger            │\n"
               "│  " CLR_CYAN "5." CLR_RESET " Exit                    │\n"
               CLR_GREEN
               "└─────────────────────────────┘\n"
               CLR_RESET);
        printf("Choice: ");

        if (!read_line(input_buf, sizeof(input_buf))) break;
        choice = atoi(input_buf);

        switch (choice) {

        case 1:
            add_new_bill(names, num_people);
            break;

        case 2:
            printf("\n" CLR_GREEN "=== Full Ledger History ===" CLR_RESET "\n\n");
            display_full_ledger();
            break;

        case 3:
            printf("\n");
            display_running_summary();
            break;

        case 4:
            printf("\n");
            clear_ledger();
            break;

        case 5:
            printf(CLR_GREEN "Goodbye!\n" CLR_RESET);
            return EXIT_SUCCESS;

        default:
            printf(CLR_RED "  Please enter a number from 1 to 5."
                   CLR_RESET "\n\n");
            break;
        }
    }

    return EXIT_SUCCESS;
}
