/* retapp.c -- a GS/OS program that returns from its entry instead of calling
 * Quit (plan 2, Task 6; the case `app-return` of scripts/a2min-gs.sh). Under
 * GS/OS there is nothing to return to, so a2min ends the run with an error:
 *   error: the program returned instead of calling Quit
 * Built as mmtest.c is: no ORCALib start-up, its own entry. */
#pragma noroot

void ret_entry(void);

/* FIRST: the load file's entry point. It returns. */
void ret_entry(void)
{
}
