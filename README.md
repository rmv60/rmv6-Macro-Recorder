# rmv6 Macro Recorder

A keyboard and mouse macro recorder for Windows.

## Use
Extract the whole zip, keep the files together, and run `rmv6.exe`.

| Key | Action |
|-----|--------|
| K | Record / save |
| J | Play (click "Times to play" to set the count) |
| L | Loop |
| O | Abort |
| P | New or choose macro by name |
| = | Keylock on/off |
| C | Clear messages |

Click a name under Saved Macros to select it. The top-left button toggles compact size.
Replace `background.gif` (16:9) to change the artwork.

## Notes
- The program captures keyboard and mouse input; recordings are saved unencrypted in `.bin` files. Don't record passwords.
- The exe is unsigned, so Windows SmartScreen may warn about it.
- Some games block or forbid macros.

## Build (MinGW-w64)
    windres rmv6.rc icon.o
    gcc -O2 rmv6.c icon.o -o rmv6.exe -mwindows -lwinmm -lgdiplus -lmsimg32 -static
