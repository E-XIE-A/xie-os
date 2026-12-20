// gfx_vol.h - whole-drive encryption for the data drive (the separate FAT32 drive, xie-drive.vhd).
//
// How it works (details in docs/drive-encryption.md):
//   * The FAT32 partition is encrypted sector by sector with AES-128-XTS (gfx_xts.cpp). One random 32 byte "volume key" does all the work.
//   * The volume key is never stored as it is. For every user that may open the drive the header (2 sectors in the empty gap before the
//     partition) holds a "slot": the volume key sealed with XChaCha20-Poly1305 under a key made from THAT user's log-on password with
//     Argon2id (a random salt per slot). Log on with the right password and the drive opens by itself; a wrong password opens nothing.
//   * Changing a password (passwd) re-seals only the 48 byte slot, so the whole drive never has to be re-encrypted.
//   * The block layer (gfx_blk.cpp) calls vol_read / vol_write, so the FAT code and every app work unchanged on top.
#ifndef GFX_VOL_H
#define GFX_VOL_H

// 0 = not encrypted, 1 = encrypted and locked, 2 = encrypted and unlocked, 3 = damaged (an earlier conversion was interrupted)
int  vol_state();
// used by the block layer: true when sector reads/writes must go through the encryption
bool vol_active();
bool vol_read(unsigned int lba, void* buf);
bool vol_write(unsigned int lba, const void* buf);

// Opens the drive with this user's password. 0 = open, 1 = the drive is not encrypted, 2 = this user has no key for it,
// 3 = wrong password, 4 = damaged, 5 = out of memory.
int  vol_unlock(const char* user, const char* pw);
// Encrypts the whole (plain) data drive in place for this user. progress(done, total) is called now and then (may be 0).
// 0 = done (and open), 1 = no separate data drive, 2 = already encrypted, 3 = this drive has no room for the header / no FAT32 partition,
// 4 = disk error (the drive may be half converted: restore it from your copy), 5 = out of memory, 6 = empty name or password.
int  vol_encrypt(const char* user, const char* pw, void (*progress)(unsigned int done, unsigned int total));
// Decrypts the drive back to a plain one. Needs the drive to be unlocked. 0 = done, 2 = not unlocked, 4 = disk error.
int  vol_decrypt(void (*progress)(unsigned int done, unsigned int total));
// Re-seals a user's slot under a new password. 0 = done, 1 = nothing to do (no encrypted drive / the user has no slot),
// 3 = the old password does not open the slot, 4 = disk error, 5 = out of memory.
int  vol_rewrap(const char* user, const char* oldpw, const char* newpw);
// Gives another user a key (needs the drive unlocked). 0 = done, 1 = no free slot, 2 = not unlocked, 4 = disk error, 5 = out of memory, 6 = empty name or password.
int  vol_add_user(const char* user, const char* pw);
// Takes a user's key away. 0 = done (or no key), 1 = refused: it is the last key, 4 = disk error.
int  vol_remove_user(const char* user);
// i = 0..5: copies the name of the user in slot i into out (16 bytes) and returns 1, or returns 0 when the slot is empty.
int  vol_slot_name(int i, char* out);
#endif
