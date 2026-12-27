# rmv6 Macro Recorder

A keyboard and mouse macro recorder for Windows.

If you're tired of TinyTask's choppy recordings or want a more interactable environment to record your macros in, this is perfect for you.

## Use
Extract zip and run `rmv6.exe`.

| Key | Action |
|-----|--------|
| K | Record / save |
| J | Play (click "Times to play" to set the count) |
| L | Loop |
| O | Abort |
| P | New or choose macro by name |
| = | Keylock on/off |
| C | Clear messages |

Click a name under Saved Macros to select it.
The top left button toggles compact size.

Advanced settings:
- Extreme accuracy records macros with higher frequency and uses more resources on your computer.
- Chain macro allows you to play multiple macros back to back. You can loop this feature.
- Mana refill is a custom macro that runs after exactly 45 loops of your main macro. This will be updated for more general use.

## Notes
- The program captures keyboard and mouse input; recordings are saved unencrypted in `.bin` files. Don't record passwords.
- The exe is unsigned, so Windows SmartScreen may warn about it.

## Build (MinGW-w64)
    windres rmv6.rc icon.o
    gcc -O2 rmv6.c icon.o -o rmv6.exe -mwindows -lwinmm -lgdiplus -lmsimg32 -static
