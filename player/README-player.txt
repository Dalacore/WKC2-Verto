White Knight Chronicles II (PC) - update 1.01
==============================================

START
  Double-click "Play White Knight Chronicles II.bat" (or the desktop shortcut).
  The GeoNet sign-in window comes first: sign in, make an account ("New account..."), or "Play Offline".

THIS FOLDER
  WKC2Native.exe ................... the game          *.ini ........ your settings (made by the game)
  gamedata\ ........................ your saves         dlc\ ......... optional GeoRama layer (see DLC & EXTRAS)
  disc\ ............................ your game files (linked or copied by Setup)
  system\ .......................... EBOOT.elf, the movie decoders (ffmpeg), the start script, the icon
  shader_cache\, vk_*.bin .......... caches the game builds itself (safe to delete; the first minutes stutter less with them)
  backups\WKC2Native.previous.exe .. the game before the last build


1. KEYBOARD + MOUSE (together with the controller)
--------------------------------------------------
  Move ............................ W A S D   (hold Left Shift to walk slowly)
  Turn the camera ................. hold the Right mouse button and move the mouse
  Camera closer / further ......... mouse wheel (outside battle)
  Reset the camera (R3) ........... X or Middle mouse button       L3 ... Z
  Talk / OK / Execute (Cross) ..... Space
  Cancel / Back (Circle) .......... Escape or Backspace
  Main menu / Sub-command (Triangle)  E
  Chat window (Square) ............ Enter
  L1 .............................. Q          R1 ................................... R
  R2 .............................. Tab        L2 ................................... Shift + Tab
  Select .......................... C          Start (pause) ........................ P
  D-pad ........................... arrow keys
  Every key can be changed (F1). "Classic keys" (arrows, Z = OK, X = Back ...) is one click away there.

  The mouse works on the game's own screens: point at a row to move the cursor, left click = choose,
  right click = back, wheel = up / down. Click an enemy, person, chest or Logic Stone to target it.


2. THE PC WINDOWS (open anywhere: title, field, battle, menus)
--------------------------------------------------------------
  F1 ... Key Bind & Controls (controller: hold Select + Start for 1 second)
  F2 ... HUD
  F3 ... the HUD layout editor
  Also in the game: Main menu > System > "Key Bind & Controls", "HUD", "Graphics Settings", "DLC & Extras".
  Mouse: click. Controller: D-pad, Cross, L1 / R1 = tabs, Circle closes. Everything is saved at once.


3. HOTBARS (F1 > Control Type)
------------------------------
  Original ....... the game's own command bar, as on the PS3.
  Cross Hotbar ... (controller) hold L2 = left side, hold R2 = right side, then D-pad / face buttons use that
                   side's slots. While holding, R1 / L1 change the set (8 sets). L2 then R2 = expanded hold.
  Keyboard Hotbar  bar 1 = keys 1 .. 0 - =, bar 2 = Shift +, bar 3 = Ctrl +, bar 4 = Alt + (up to 10 bars).
                   Click a slot to use it; point at it for the game's name, cost and why it can't be used.
  The game decides everything, exactly as with its own bar (gauge, AC, MP, range, combos).
  The bars show only in combat (HUD > Hotbar Display > "Show hotbars" = Always to keep them).
  WKC2 has one wait per character: after a command the Action Gauge refills; the used slot shows the seconds.
  Edit the slots: the pencil beside bar 1 or "Edit cross hotbar" (drag skills onto slots).
  Combat Setup > Edit Commands shows on each command where it lands on your bars (Keyboard: the key, Cross: the
  button) and lets you choose another button or key for it (click the badge, or L3).
  Move / resize the bars: the editor's "Move / resize bars", HUD > Hotbar Display, or F3.


4. HUD LAYOUT EDITOR (F3)
-------------------------
  Every part of the HUD has a box: drag = move, corners / wheel = size, the eye = hide, right-click = put back.
  Snapping with guide lines (hold Alt for none). Undo / Redo, Save / Cancel. Controller: D-pad = choose,
  left stick = move, R2 / L2 = size, Square = put back, Triangle = hide, Start = save, Circle = cancel.
  Saved in hud-layout.ini; it fits every window size and every Internal Resolution.


5. GRAPHICS (System > Graphics Settings)
----------------------------------------
  Internal Resolution (720p original, 1440p, 2160p, and SSAA above), Multisampling, Anti-Aliasing (FXAA / SMAA),
  Field of View, World Distance, NPC Distance, Distance Fog, Shadow Quality, Bloom, Background Blur, Sharpening,
  Brightness, Window Mode, Output Resolution, VSync, Frame Rate Limit (30 / 40 / 60), Anisotropic Filtering,
  FPS Counter. Internal Resolution and Multisampling need Vulkan (the default Graphics API).
  The PC windows (F1 / F2 / F3, hotbars) are drawn with Vulkan only.


6. DLC & EXTRAS (System > DLC & Extras)
---------------------------------------
  Unlocks the 1.01 items (Art. Plans, Job Tickets, Token Storage Ticket) and the DLC: Knight Tickets, DLC
  hairstyles, colour sets, recipes, licences, makeover / reset tickets, boost tickets and the paid GeoRama parts.
  Each category is its own On / Off row. Licence items and GeoRama parts change at the next game start.
  The items appear in Items > Online Items after you sign in to GeoNet ("Can't load data while offline" offline,
  as on a PS3). Owning DLC is not written into your save; things you build or use with it are.
  GeoRama parts also need dlc\p0102h.psarc.sdat (the GeoRama layer); without it the other categories still work.


7. SAVING, LOADING, QUITTING
----------------------------
  Logic Stone > Save shows the PS3 save list: "New Data" or overwrite a save (asks first). Triangle / Delete
  deletes (asks first). Continue on the title screen shows the same list.
  Quit: Main menu > System > Exit Game, the window's X, or Alt+F4. The game asks first, and if it is saving it
  waits until "Saving..." is done.
  Coming from RPCS3? Start "Save Manager.bat" in this folder: pick your RPCS3 save and press Import to carry
  your character over (Export copies a PC save back into RPCS3). It backs up anything it would replace into
  save-backups\ and never deletes anything.


8. GEONET
---------
  The sign-in window: your account name becomes your online name. "Remember me" keeps you signed in on this PC
  for 30 days ("Sign in automatically" skips the window). Names and passwords go to the server over HTTPS.
  The game connects to the community GeoNet server, play.wkcgeo.net, out of the box. To use another server, put
  server=host:port in geonet-login.ini (next to WKC2Native.exe).


9. UPDATES
----------
  When a new version is out, the sign-in window shows "Update vX.Y is available" with "What's new" and
  "Update now...". Update now closes the game, downloads the new version's source from GitHub and rebuilds the
  game in its own window with your build folder (a while), then installs it. Saves and settings are kept; the old
  program stays in backups\. If the update stops with an error, the old version still works. No update check:
  put update_check=0 in geonet-login.ini.


10. IF SOMETHING IS WRONG
-------------------------
  - Black screen or no window: update your graphics driver (Vulkan). Graphics API "DirectX 12" is a fallback.
  - Movies silent or missing: system\ffmpeg must hold the FFmpeg DLLs (re-run the build's install step).
  - Settings broken: delete the .ini file in question; the game makes a fresh one.
