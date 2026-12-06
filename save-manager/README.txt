WKC2 Verto - Save Manager
=========================

Brings your White Knight Chronicles II saves from RPCS3 into the PC game (Import), or copies PC saves back
into RPCS3 (Export). The game's installer puts "Save Manager.bat" into your game folder; you can also run
it from here.

  1. Start "Save Manager.bat".
  2. Your RPCS3 folder (the one with dev_hdd0 inside) and your game folder are filled in when the Save
     Manager can find them; otherwise press Browse. Both are remembered.
  3. Left list = your RPCS3 saves, right list = the PC game's saves. Pick one or more and press
     "Import selected -> PC game" (or "<- Export selected to RPCS3").

Safety
  - Import only reads your RPCS3 saves. Export only writes into RPCS3 after you confirm.
  - Whatever a copy would replace is first copied to <game folder>\save-backups\<date-time>-<what>\.
    Nothing is ever deleted. "Open backups folder" shows them.
  - Close the game before importing, and RPCS3 before exporting.

How it works
  RPCS3 (like a PS3) keeps a binary PARAM.SFO in each save folder; the PC game keeps a text PARAM.SFO and
  lists protected files in PARAM.PFD. The save data itself (SYS-DATA, ICON0.PNG) is identical in both, so
  only PARAM.SFO / PARAM.PFD are converted. An imported save's original PARAM.SFO is kept in
  save-backups\meta so exporting it again gives RPCS3 a valid save.
