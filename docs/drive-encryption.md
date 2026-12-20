# Whole-drive encryption and `passwd` (December 19, 2026)

## What it protects
If someone gets your `xie-drive.vhd` (a copied file, a lost disk), they see random bytes: no file names, no folder layout, no free-space pattern (even the empty sectors are encrypted). Without a password nothing can be read.

It does **not** protect a drive that is already open (logged on), and it does not protect the boot stick / `os.img` itself (those hold the operating system, no secrets). It works on the separate data drive only.

## Using it (Terminal)
| Command | What it does |
|---|---|
| `passwd` | Change your log-on password (asks the old one, the new one twice). Also re-seals your drive key, so you never need to touch the drive. |
| `driveenc status` | Says whether the data drive is plain, encrypted and locked, or encrypted and open, and which accounts have a key. |
| `driveenc on` | Encrypts the whole data drive in place with the password of the account you are logged on as. **Make a copy of `xie-drive.vhd` first and do not switch off until it says Done.** |
| `driveenc adduser <name>` | Gives another account a key (the drive must be open; you type THEIR password). |
| `driveenc off` | Decrypts the drive again (needs the drive open). |

After `driveenc on`, the log-on password opens the drive by itself at every log-on. An account without a key logs on normally but sees "No data drive".

## How it works
* **Cipher:** AES-128-XTS (IEEE 1619), the standard disk mode. Every 16-byte block of every 512-byte sector is tweaked by its position, so identical data looks different everywhere and re-writing a sector leaks nothing extra. (A plain stream cipher would be a two-time pad on re-written sectors: not acceptable.)
* **Speed without tables:** the AES is bitsliced (`gfx_xts.cpp`): a sector is 32 blocks, 32 is the width of a CPU word, so the blocks are turned on their side and every step is AND/XOR on whole words. There are no table look-ups that depend on the key or the data, so no cache side channel. About 6x faster than the byte-wise AES used for TLS. On the build host: about 5.7 MB/s (`tools/xts_test.py` prints it).
* **Keys:** one random 32-byte volume key. For every account the header holds a *slot*: the volume key sealed with XChaCha20-Poly1305 under a key made from that account's password with Argon2id (8 MB, 8 passes, own random salt). The account name is authenticated inside the seal, so a slot can't be relabelled to another account. Changing a password re-seals one 48-byte slot; the data is never re-encrypted.
* **Layout:** sector 0 stays plain (partition table; the FAT32 entry's type changes `0x0C` -> `0xDA` so Windows won't offer to format it). Sectors 8-9 are the header (inside the empty gap before the partition that `tools/xiedrive.py` leaves). The FAT32 partition is encrypted, XTS unit number = sector counted from the partition start. `gfx_blk.cpp` calls `vol_read`/`vol_write` (`gfx_vol.cpp`), so the FAT code and all apps are unchanged.
* **Never removing the last key:** deleting a profile removes its slot, but the last slot is kept (the drive would be lost forever otherwise).

## Limits (honest)
* No authentication of the data (XTS can't tell if someone changed ciphertext; the result would be garbage in that 16-byte block). Same as BitLocker/LUKS defaults.
* The AES-128 key size (128-bit security) was chosen for speed; AES-256 can come later.
* An empty password can't hold a key; give the account a password first.
* A power cut during `driveenc on` / `off` leaves the drive half converted: XIE then says "damaged". Keep a copy.
* Passwords: the same password protects the log-on hash (on the boot disk) and the drive slot (on the drive), each with its own salt. An attacker with both can try guesses against either; both cost a memory-hard Argon2id run per guess.
* Only the separate IDE data drive. A data partition on the boot stick is not supported yet.

## Tests
* `python3 tools/xts_test.py`: 851 checks against OpenSSL (`cryptography` XTS): encrypt and decrypt, units from 0 to 2^64-1, random and all-zero sectors, round trips, AddressSanitizer + UBSan.
* In XIE under QEMU (40 MB drive): `driveenc on` -> on the host the partition type is `0xDA`, the header is there, the secret text and `FAT32` text are gone, no all-zero sector is left; reboot -> the log-on password opens the drive by itself; `passwd` -> old password refused, new one opens the drive; a file written through the encrypted drive, then `driveenc off` -> a normal FAT32 drive again that `xiedrive.py` can read, header erased.
