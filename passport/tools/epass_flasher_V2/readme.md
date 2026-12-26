# ePass Flasher

A Python tool to flash ePass devices.

this branch is much simpler than the main branch.

it use u-boot dtoverlay to patch device tree.

## Passport NAND flashing (Rev1 and Rev2)

For project NAND updates, **pass `--erase-data` explicitly** with the matching board image. This clears the onboard data partition, including settings and old OverlayFS app copies. Back up data first. The SD card is unaffected. Skip erasure only when explicitly preserving onboard data.

Use a visible foreground console. Readback is optional via `--readback`. Check the log for `data-erase flag on` and `SUCCESS`.

- `flash_rev1_nand.py` automatically detects when it has no attached console window (`GetConsoleWindow() == 0`) during real flashing, spawns itself in a visible `CREATE_NEW_CONSOLE` (`SW_SHOWNORMAL`) window, and `.wait()`s for completion.
- For an asynchronous launch, use PowerShell `Start-Process` with `-WindowStyle Normal` and separate arguments including `--in-window`. Use `-Wait` only when waiting for completion.
