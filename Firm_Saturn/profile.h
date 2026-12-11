/*
 * Profiles: who's playing (profile.c; devdocs/menu/profiles.md). Shared by the menu and the
 * profiles app (Firm_Apps/profiles), so no menu types here.
 *
 * /SAROO/users/profiles.txt (TAB-separated; "#" comments):
 *     profiles<TAB>on|off
 *     <id><TAB>A|-<TAB><code hash or ->TAB><avatar or ->TAB><name>[<TAB><non-admin code hash>]
 * The sixth field (2026-10-27, devdocs/14), only when an admin has one: a second passcode that
 * signs in as that admin with the games marked Admins Only nowhere, and nothing to say so.
 * The id names the user's folder, /SAROO/users/<id>/ (SS_SAVE.BIN, SS_MEMS.BIN, status.txt):
 * "u0", the first admin, keeps the root files (/SAROO/SS_SAVE.BIN, /SAROO/status.txt), so with
 * profiles off, or before they existed, nothing moves. An avatar is /SAROO/users/avatars/<avatar>.img.
 * /SAROO/users/hidden.txt: one status key a line (Category/Folder or Folder), the games only
 * admins see.
 *
 * PROFILE_REC, in SDRAM, kept across games and resets (gone with the power, like the MCU's
 * state): the user chosen, and what the MCU's save files are set to (SSCMD_PROFILE).
 */

#ifndef _PROFILE_H_
#define _PROFILE_H_

#define PROFILE_REC_ADDR   0x223ef080   // PROFILE_REC (64 bytes to 0x223ef0c0)
#define PROFILE_TEXT_ADDR  0x223ef100   // profiles.txt, then hidden.txt, as read (profile.c)
#define PROFILE_TEXT_MAX   0x00000b00   // ... 2.75 KB
#define PROFILE_ICON_ADDR  0x223efc00   // the user's round icon, <avatar>.ico as read (552 bytes:
#define PROFILE_ICON_SIZE  552          // 'SICO', w, h, 16 x RGB555, 32x32 at 4 bits; avatartool),
                                        // up to GINFO_POOL_ADDR. The main menu draws it (home.c)
#define PROFILE_DIR        "/SAROO/users"
#define PROFILE_FILE       "/SAROO/users/profiles.txt"
#define PROFILE_HIDDEN     "/SAROO/users/hidden.txt"
#define PROFILE_AVATARS    "/SAROO/users/avatars"
#define PROFILE_APP        "/SAROO/APPS/profiles.bin"
#define PROFILE_ID_MAX     15           // an id: 1-15 of A-Z a-z 0-9 _ (the MCU checks too)
#define PROFILE_NAME_MAX   23
#define PROFILE_MAGIC      0x50524f46   // "PROF"

typedef struct {
	unsigned int magic;                 // PROFILE_MAGIC: a user is chosen
	char id[16];                        // its id ("u0": the root files)
	char mcu_id[16];                    // the folder the MCU's save files are from ("": the root)
	unsigned char admin;                // the user is an admin
	unsigned char on;                   // profiles are on (profiles.txt's first line)
	unsigned char held;                 // A+B+C+Start signed out and is still held (profile_chord())
	unsigned char limited;              // signed in with the admin's non-admin passcode: not an admin this session
	unsigned char pad[28];
}PROFILE_REC;

#endif
