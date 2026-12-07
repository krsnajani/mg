/* This file is in the public domain. */

/*
 * Native spell checking via libaspell.
 */

#include <ctype.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <aspell.h>

#include "def.h"
#include "kbd.h"
#include "macro.h"

#define MAX_SUGS	9
#define MAX_WORD_LEN	256

static struct AspellConfig	*spell_cfg;
static struct AspellSpeller	*speller;
static char			 spell_dict[64];

static int
is_word_byte(unsigned char c)
{
	return (isalpha(c) || c >= 0x80);
}

static int
is_spellable_attr(int cls)
{
	return (cls == SYN_NONE || cls == SYN_COMMENT ||
	    cls == SYN_STRING || cls == SYN_HEADING || cls == SYN_QUOTE);
}

static struct AspellSpeller *
ensure_speller(void)
{
	struct AspellCanHaveError *ret;

	if (speller != NULL)
		return (speller);

	if (spell_cfg == NULL) {
		spell_cfg = new_aspell_config();
		if (spell_cfg == NULL) {
			dobeep();
			ewprintf("Spell: out of memory");
			return (NULL);
		}
	}
	aspell_config_replace(spell_cfg, "encoding", "utf-8");
	if (spell_dict[0] != '\0')
		aspell_config_replace(spell_cfg, "lang", spell_dict);

	ret = new_aspell_speller(spell_cfg);
	if (aspell_error_number(ret) != 0) {
		dobeep();
		ewprintf("Spell: %s", aspell_error_message(ret));
		delete_aspell_can_have_error(ret);
		return (NULL);
	}
	speller = to_aspell_speller(ret);
	return (speller);
}

void
spell_cleanup(void)
{
	if (speller != NULL) {
		delete_aspell_speller(speller);
		speller = NULL;
	}
	if (spell_cfg != NULL) {
		delete_aspell_config(spell_cfg);
		spell_cfg = NULL;
	}
}

/*
 * Find the next spellable word in line lp starting at or after *pos.
 * Returns TRUE and sets [*start, *end) if found, FALSE otherwise.
 */
static int
next_word_in_line(const struct line *lp, int pos, int limit, int *start, int *end)
{
	int len = llength(lp);
	int i, j;

	if (limit > len)
		limit = len;
	i = pos;
	while (i < limit) {
		unsigned char c = (unsigned char)lgetc(lp, i);
		if (is_word_byte(c))
			break;
		i++;
	}
	if (i >= limit)
		return (FALSE);

	j = i;
	while (j < limit) {
		unsigned char c = (unsigned char)lgetc(lp, j);
		if (is_word_byte(c)) {
			j++;
		} else if (c == '\'' && j > i && j + 1 < limit &&
		    is_word_byte((unsigned char)lgetc(lp, j + 1))) {
			j++;
		} else {
			break;
		}
	}
	*start = i;
	*end = j;
	return (TRUE);
}

/*
 * Extract a word from lp[start..end) into buf (NUL-terminated).
 * Returns word length, or -1 if it exceeds bufsz - 1.
 */
static int
extract_word(const struct line *lp, int start, int end, char *buf, size_t bufsz)
{
	int len = end - start;

	if (len <= 0 || (size_t)len >= bufsz)
		return (-1);
	memcpy(buf, ltext(lp) + start, (size_t)len);
	buf[len] = '\0';
	return (len);
}

/*
 * Interactively check and optionally replace the word at lp[start..end).
 * Moves dot to end of word before prompting.
 */
static int
check_word_interactive(struct line *lp, int line_no, int start, int end,
    int *rcnt, int *quit)
{
	char				 word[MAX_WORD_LEN];
	char				 sugs[MAX_SUGS][MAX_WORD_LEN];
	char				 prompt[NFILEN];
	char				 news[NPAT];
	const struct AspellWordList	*wlist;
	struct AspellStringEnumeration	*els;
	const char			*sug;
	int				 wlen, nsugs = 0, i, s;
	size_t				 off;

	*quit = FALSE;
	wlen = extract_word(lp, start, end, word, sizeof(word));
	if (wlen <= 0)
		return (TRUE);

	if (aspell_speller_check(speller, word, wlen) != 0)
		return (TRUE);

	curwp->w_dotp = lp;
	curwp->w_doto = end;
	if (line_no > 0)
		curwp->w_dotline = line_no;
	curwp->w_rflag |= WFMOVE;

	wlist = aspell_speller_suggest(speller, word, wlen);
	if (wlist != NULL) {
		els = aspell_word_list_elements(wlist);
		while (nsugs < MAX_SUGS &&
		    (sug = aspell_string_enumeration_next(els)) != NULL) {
			strlcpy(sugs[nsugs], sug, sizeof(sugs[nsugs]));
			nsugs++;
		}
		delete_aspell_string_enumeration(els);
	}

	off = (size_t)snprintf(prompt, sizeof(prompt), "\"%s\": ", word);
	for (i = 0; i < nsugs && off < sizeof(prompt); i++) {
		char item[MAX_WORD_LEN + 8];
		int ilen;

		ilen = snprintf(item, sizeof(item), "%d:%s ", i + 1, sugs[i]);
		if (ilen < 0 || off + (size_t)ilen + 32 >= (size_t)ncol ||
		    off + (size_t)ilen >= sizeof(prompt))
			break;
		strlcpy(prompt + off, item, sizeof(prompt) - off);
		off += (size_t)ilen;
	}
	if (nsugs == 0)
		strlcat(prompt, "(no suggestions) ", sizeof(prompt));
	strlcat(prompt, "[r]ep [i]ns [a]cc [SP]skip [q]uit", sizeof(prompt));

	for (;;) {
		int c;

		update(CMODE);
		ewprintf("%s", prompt);
		c = getkey(FALSE);
		if (c >= '1' && c <= '0' + nsugs) {
			int idx = c - '1';
			if (lreplace((RSIZE)wlen, sugs[idx]) == FALSE)
				return (FALSE);
			aspell_speller_store_replacement(speller, word, wlen,
			    sugs[idx], -1);
			(*rcnt)++;
			return (TRUE);
		}
		switch (c) {
		case 'r':
		case 'R':
			if (eread("Replace \"%s\" with: ", news, sizeof(news),
			    EFNUL | EFNEW | EFCR, word) == NULL)
				break;
			if (news[0] != '\0') {
				if (lreplace((RSIZE)wlen, news) == FALSE)
					return (FALSE);
				aspell_speller_store_replacement(speller, word,
				    wlen, news, -1);
				(*rcnt)++;
			}
			return (TRUE);
		case 'i':
		case 'I':
			aspell_speller_add_to_personal(speller, word, wlen);
			aspell_speller_save_all_word_lists(speller);
			return (TRUE);
		case 'a':
		case 'A':
			aspell_speller_add_to_session(speller, word, wlen);
			return (TRUE);
		case ' ':
		case 'n':
		case 'N':
			return (TRUE);
		case 'q':
		case 'Q':
		case CCHR('M'):
			*quit = TRUE;
			return (TRUE);
		case CCHR('G'):
			(void)ctrlg(FFRAND, 0);
			*quit = TRUE;
			return (TRUE);
		case CCHR('['):
			ungetesc();
			*quit = TRUE;
			return (TRUE);
		default:
			dobeep();
			s = nsugs;
			if (s > 0)
				ewprintf("1-%d:replace, r:custom, i:insert, a:accept, SP:skip, q:quit", s);
			else
				ewprintf("r:custom, i:insert, a:accept, SP:skip, q:quit");
			break;
		}
	}
}

/*
 * Check the word at or around point. Bound to M-$.
 */
int
ispellword(int f, int n)
{
	struct line	*lp = curwp->w_dotp;
	int		 doto = curwp->w_doto;
	int		 len = llength(lp);
	int		 start, end, rcnt = 0, quit = 0;
	char		 word[MAX_WORD_LEN];

	if (macrodef) {
		dobeep();
		ewprintf("Can't spell-check in macro");
		return (FALSE);
	}
	if (ensure_speller() == NULL)
		return (FALSE);

	/* Find word at or just before dot */
	if (doto > 0 && (doto == len || !is_word_byte((unsigned char)lgetc(lp, doto)))) {
		if (is_word_byte((unsigned char)lgetc(lp, doto - 1)))
			doto--;
	}
	if (doto < len && is_word_byte((unsigned char)lgetc(lp, doto))) {
		start = doto;
		while (start > 0) {
			unsigned char prev = (unsigned char)lgetc(lp, start - 1);
			if (is_word_byte(prev)) {
				start--;
			} else if (prev == '\'' && start >= 2 &&
			    is_word_byte((unsigned char)lgetc(lp, start - 2))) {
				start--;
			} else {
				break;
			}
		}
		end = doto;
		while (end < len) {
			unsigned char cur = (unsigned char)lgetc(lp, end);
			if (is_word_byte(cur)) {
				end++;
			} else if (cur == '\'' && end + 1 < len &&
			    is_word_byte((unsigned char)lgetc(lp, end + 1))) {
				end++;
			} else {
				break;
			}
		}
	} else {
		if (!next_word_in_line(lp, doto, len, &start, &end)) {
			ewprintf("No word at point");
			return (TRUE);
		}
	}

	if (extract_word(lp, start, end, word, sizeof(word)) <= 0) {
		ewprintf("Word too long");
		return (FALSE);
	}
	if (aspell_speller_check(speller, word, end - start) != 0) {
		ewprintf("\"%s\" is correct", word);
		return (TRUE);
	}
	if (check_word_interactive(lp, curwp->w_dotline, start, end,
	    &rcnt, &quit) == FALSE)
		return (FALSE);
	curwp->w_rflag |= WFFULL;
	update(CMODE);
	if (rcnt > 0)
		ewprintf("Replaced \"%s\"", word);
	else
		eerase();
	return (TRUE);
}

static int
spell_check_range(struct line *startlp, int starto, int startline,
    struct line *endlp, int endo)
{
	struct line	*lp = startlp;
	int		 pos = starto;
	int		 line_no = startline;
	int		 rcnt = 0, quit = 0;

	while (lp != curbp->b_headp) {
		int limit = (lp == endlp) ? endo : llength(lp);
		int start, end;

		while (next_word_in_line(lp, pos, limit, &start, &end)) {
			if (check_word_interactive(lp, line_no, start, end,
			    &rcnt, &quit) == FALSE)
				return (FALSE);
			if (quit)
				goto done;
			/*
			 * If lreplace ran, curwp->w_dotp/w_doto is right after
			 * the replacement, and lp/limit may have changed.
			 */
			lp = curwp->w_dotp;
			pos = curwp->w_doto;
			if (lp == endlp && end <= endo) {
				/* Adjust endo for length delta if same line */
				int delta = curwp->w_doto - end;
				endo += delta;
				limit = endo;
			} else {
				limit = (lp == endlp) ? endo : llength(lp);
			}
			if (pos < end && curwp->w_doto == end)
				pos = end;
		}
		if (lp == endlp)
			break;
		lp = lforw(lp);
		pos = 0;
		line_no++;
	}
done:
	curwp->w_rflag |= WFFULL;
	update(CMODE);
	if (rcnt == 1)
		ewprintf("Spell-checking done (1 replacement)");
	else
		ewprintf("Spell-checking done (%d replacements)", rcnt);
	return (TRUE);
}

/*
 * Check spelling of the entire current buffer.
 */
int
ispellbuffer(int f, int n)
{
	if (macrodef) {
		dobeep();
		ewprintf("Can't spell-check in macro");
		return (FALSE);
	}
	if (ensure_speller() == NULL)
		return (FALSE);

	return (spell_check_range(bfirstlp(curbp), 0, 1,
	    blastlp(curbp), llength(blastlp(curbp))));
}

/*
 * Check spelling of the active region.
 */
int
ispellregion(int f, int n)
{
	struct region	 reg;
	struct line	*lp, *endlp;
	int		 line_no = 1;

	if (macrodef) {
		dobeep();
		ewprintf("Can't spell-check in macro");
		return (FALSE);
	}
	if (ensure_speller() == NULL)
		return (FALSE);
	if (getregion(&reg) != TRUE)
		return (FALSE);

	/* Find starting line number and ending line/offset */
	for (lp = bfirstlp(curbp); lp != reg.r_linep; lp = lforw(lp))
		line_no++;

	lp = reg.r_linep;
	RSIZE rem = reg.r_size;
	int cur_o = reg.r_offset;
	while (rem > 0 && lp != curbp->b_headp) {
		int avail = llength(lp) - cur_o;
		if ((RSIZE)avail >= rem) {
			endlp = lp;
			return (spell_check_range(reg.r_linep, reg.r_offset,
			    line_no, endlp, cur_o + (int)rem));
		}
		rem -= (RSIZE)avail + 1; /* +1 for newline */
		lp = lforw(lp);
		cur_o = 0;
	}
	endlp = blastlp(curbp);
	return (spell_check_range(reg.r_linep, reg.r_offset, line_no,
	    endlp, llength(endlp)));
}

/*
 * Change the active aspell dictionary (e.g. en_US, en_GB, fr).
 */
int
ispelldict(int f, int n)
{
	char	 dict[64];
	char	*rep;

	if ((rep = eread("Dictionary (current %s): ", dict, sizeof(dict),
	    EFNEW | EFCR, spell_dict[0] ? spell_dict : "default")) == NULL)
		return (ABORT);
	if (rep[0] == '\0')
		return (FALSE);

	strlcpy(spell_dict, rep, sizeof(spell_dict));
	if (speller != NULL) {
		delete_aspell_speller(speller);
		speller = NULL;
	}
	if (ensure_speller() == NULL)
		return (FALSE);

	if (curbp->b_flyspell)
		curwp->w_rflag |= WFFULL;
	ewprintf("Dictionary set to %s", spell_dict);
	return (TRUE);
}

/*
 * Toggle inline spell-check highlighting in the current buffer.
 */
int
flyspellmode(int f, int n)
{
	if (f & FFARG)
		curbp->b_flyspell = (n > 0) ? 1 : 0;
	else
		curbp->b_flyspell = !curbp->b_flyspell;

	if (curbp->b_flyspell && ensure_speller() == NULL) {
		curbp->b_flyspell = 0;
		return (FALSE);
	}
	curwp->w_rflag |= WFFULL;
	ewprintf("Flyspell mode %sabled", curbp->b_flyspell ? "en" : "dis");
	return (TRUE);
}

/*
 * Mark misspelled words on line lp in attr[] with SYN_SPELL.
 */
void
spell_mark_line(struct buffer *bp, const struct line *lp, char *attr)
{
	int	 len = llength(lp);
	int	 pos = 0, start, end;
	char	 word[MAX_WORD_LEN];

	if (!bp->b_flyspell || attr == NULL || len <= 0)
		return;
	if (speller == NULL && ensure_speller() == NULL)
		return;

	while (next_word_in_line(lp, pos, len, &start, &end)) {
		if (is_spellable_attr((unsigned char)attr[start])) {
			int wlen = extract_word(lp, start, end, word,
			    sizeof(word));
			if (wlen > 0 &&
			    aspell_speller_check(speller, word, wlen) == 0) {
				memset(attr + start, SYN_SPELL, (size_t)wlen);
			}
		}
		pos = end;
	}
}
