/* Savestate files: <pref path>/state/<rom crc32>/state<N>.sav (slots 1-9). Frame boundaries only. */
#ifndef SAVESTATE_H
#define SAVESTATE_H
/* both return 0 on success, else a message for the OSD in err */
int savestate_save(int slot, char *err, int errn);
int savestate_load(int slot, char *err, int errn);
#endif
