/* This file is in the public domain. */

/*
 * Typst mode.  Tags the buffer so that syntax highlighting picks the
 * Typst rules.  Enabled automatically for *.typ files.
 */

#include <signal.h>
#include <stdio.h>

#include "def.h"
#include "kbd.h"
#include "funmap.h"

/* Pull in from modes.c */
extern int changemode(int, int, char *);

static struct KEYMAPE (1) typstmodemap = {
	0,
	1,		/* 1 to avoid 0 sized array */
	rescan,
	{
		/* unused dummy entry, see keymap.c */
		{
			(KCHAR)0, (KCHAR)0, NULL, NULL
		}
	}
};

static int
typstmode(int f, int n)
{
	return (changemode(f, n, "typst"));
}

void
typstmode_init(void)
{
	funmap_add(typstmode, "typst-mode", 0);
	maps_add((KEYMAP *)&typstmodemap, "typst");
#ifdef ENABLE_AUTOEXEC
	(void)add_autoexec("*.typ", "typst-mode");
#endif
}
