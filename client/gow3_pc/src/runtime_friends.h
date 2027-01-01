/* Stragglers, lab: the game's own friends menu without PSN (runtime_friends.c). */
#pragma once
#include <stddef.h>
#include <stdint.h>

int gow3_friends_on(void);                       /* GOW3_FRIENDS=1 with GOW3_PARTY_FILE */
void gow3_friends_start(const unsigned char *image, const wchar_t *path);
void gow3_friends_tick(int place);               /* ten times a second, from runtime_party.c. place: 0 title, 1 menu, 2 busy */
void gow3_friends_callbacks(void);               /* from sceNpCheckCallback: the game's own thread */
int gow3_friends_send_open(const unsigned char *param); /* InvitationDialog, both windows. 1: it stays open (the list of invitations) */
int gow3_friends_window_done(void);
/* The list of invitations and the pad (runtime_pad.c): the buttons that went down since the last sample. */
enum { FRIENDS_UP = 1, FRIENDS_DOWN = 2, FRIENDS_ACCEPT = 4, FRIENDS_DECLINE = 8, FRIENDS_CLOSE = 16 };
int gow3_friends_window_open(void);
void gow3_friends_window_pad(unsigned pressed);

/* For the test. */
int gow3_friends_name(const char *name);
int gow3_friends_json(char *out, size_t size, const char *names, const char *title, const char states[3][129]);
int gow3_friends_game_data(char *out, const char *own, size_t length, int doing);
int gow3_friends_line(const char *line, size_t length, char name[17]);
int gow3_friends_invites(const char *text, char ids[][17], char names[][17], int most);
// Stragglers Online changes on 2026-12-29. See CHANGES.md.
