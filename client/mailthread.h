/*
 * mailthread - the conversation view of Mail's list: which messages of one folder belong together (Message-ID, References and In-Reply-To; a reply by its
 * subject too) and the rows that are shown for them. Owner: mailthread.c.
 */
#ifndef MELLAGUI_MAILTHREAD_H
#define MELLAGUI_MAILTHREAD_H

#include <stdbool.h>
#include <stdint.h>

#include "imap.h"

struct mt_row {
    int m;                  /* the message (index into ms) */
    int count;              /* on the first row of a conversation of several: how many; else 0 */
    bool child;             /* a further message of an opened conversation */
    bool open;              /* (on the first row) the others are shown */
    bool unread;            /* (on the first row) something in the conversation is unread */
};

/* ms is newest first, and so are the conversations (by their newest) and the messages in one. A conversation is opened when the uid of any of its messages is
 * in open[]. rows[] and th[] hold n each; th[i] becomes the conversation of message i (the index of its newest). Without group every message is its own.
 * Returns the number of rows. */
int mt_rows(const struct imap_msg *ms, int n, bool group, const uint32_t *open, int nopen, struct mt_row *rows, int *th);
int mt_selftest(void);                  /* how many checks failed */

#endif
