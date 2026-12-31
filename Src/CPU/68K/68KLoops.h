/*
 * 68KLoops.h
 *
 * Skips the iterations of short loops that only wait or count: for a word of memory that does
 * not change while the 68K runs, for a time, or for either of them.
 */

#ifndef INCLUDED_68KLOOPS_H
#define INCLUDED_68KLOOPS_H

#ifdef __cplusplus
extern "C" {
#endif

#define M68K_LOOP_SIZE 32        /* bytes, up to the branch */

/* For m68k_execute(), after a branch from REG_PPC back to REG_PC that is no further than that */
void m68k_follow_loop(void);
/* What is known of the loops is no longer so: there is another program */
void m68k_forget_loops(void);

#ifdef __cplusplus
}
#endif

#endif	/* INCLUDED_68KLOOPS_H */
