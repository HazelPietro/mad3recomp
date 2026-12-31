Madagascar 3: The Video Game Recompiled
=======================================

A native Windows and Linux PC recompilation of DreamWorks Madagascar 3: The Video Game
(Xbox 360, Title ID 44500801), built with ReXGlue 0.16.1 and Clang.

Version 1.0.2 - see CHANGELOG.md and the official GitHub releases
(v1.0.2-windows and v1.0.2-linux).

Run
---
Double-click Madagascar3Launcher.exe.

The launcher is the recommended way to start the game:
  1. Game disc ownership check
     Click "Locate ISO..." and choose your own Xbox 360 disc image of
     Madagascar 3. The launcher scans the image for the game's exact
     default.xex executable (Title ID 44500801, SHA-256
     38d0d7e6665c89567b0566dff387d2925a0b7f001367b99fe08bfd48e32fd1a0)
     and verifies the match. Play stays disabled until a valid disc image is
     verified. The path, file size/timestamp and executable offset are cached
     in launcher.ini; every Play click re-checks the executable hash, and a
     changed or newly selected file is scanned again. The launcher does not
     copy game data from the ISO.

  2. Settings (same options as the in-game F6 menu)
     - Players and controls: Player 1 and Player 2 sources (Auto, Keyboard 1,
       Keyboard 2, Controller 1-4, None), saved to input.ini. Player 3 and 4
       slots were removed from the launcher and F6 menu because the game only
       uses two players; input.ini writes p3/p4 as auto for compatibility.
     - Resolution and display: 960x540 / 1280x720 / 1600x900 / 1920x1080 /
       2560x1440 / 3200x1800 / 3840x2160 window, borderless fullscreen, render
       resolution 854x480 / 960x540 / 1280x720 / 1600x900 / 1920x1080 /
       2560x1440 / 3200x1800 / 3840x2160, and FPS cap: 30 / 60 / 120 / 240 /
       Unlocked. 3840x2160 is the largest render preset; ReXGlue video-mode
       settings accept up to 4095 px per axis. Window presets only request the
       output window size and do not change the internal render resolution. The
       FPS cap limits rendered/presented frames; the game simulation always
       runs at a fixed 30 Hz regardless of the cap. "Scale internal resolution
       for high FPS caps" (on by default) controls the startup high-FPS video
       mode scaling; turning it off keeps the chosen render mode at every cap
       (saved as mad3.scale_internal_resolution_for_fps in Madagascar3.toml).
     - Graphics and shaders: anisotropic filtering 1x-16x, FXAA Off/FXAA/
       FXAA Extreme, supersampling 1x/2x, presentation dither on/off.
     - On-screen tools: FPS counter, RTA speedrun timer, and IGT speedrun
       timer (pauses while a loading screen is active). Saved to launcher.ini
       and drawn in-game without blocking input. While playing:
         F7 or tap controller Back+Start      pause / resume both timers
         F8 or hold controller LT+RT (1 sec)  reset both to 00:00.000 and run
       They can be turned on/off here in the launcher at any time.

  3. Play
     Saves Madagascar3.toml, input.ini and launcher.ini, then starts
     Madagascar3.exe. Keep the launcher, Madagascar3.exe, its DLLs,
     Madagascar3.toml, input.ini and the assets folder together.

Starting Madagascar3.exe directly cannot bypass the disc check. The launcher
records the verified ISO in launcher.ini, and Madagascar3.exe re-hashes the
game's exact default.xex from that ISO on every launch before it boots the
title. If there is no launcher-verified disc, or the ISO was moved/changed, a
direct launch shows a "Game disc required" error and exits; run the launcher
to locate and verify the disc again.

Linux AppImage (v1.0.2-linux)
-----------------------------
The Linux release is a self-contained x86-64 AppImage and has no separate GUI
launcher; use the in-game F6 options menu and the config files it creates.

Requirements:
  - x86-64 Linux desktop with Vulkan-capable graphics drivers.
  - glibc 2.38 or newer (Ubuntu 24.04+, Debian 13+, etc.).
  - X11 or Wayland libraries and the normal desktop SDL3 runtime dependencies.
    The bundled SDL3 includes Linux HIDAPI (hidraw via system libudev.so.1 and
    libusb via libusb-1.0.so.0 when available), so controllers such as the
    Steam Controller are detected.
  - Your own legally owned Xbox 360 disc image of Madagascar 3 (Title ID
    44500801); no game assets are included in the release.

Quick start:
  1. Download mad3recomp-x86_64.AppImage and README_LINUX.txt from the
     v1.0.2-linux GitHub release and make the AppImage executable:
       chmod +x mad3recomp-x86_64.AppImage
  2. Put your own Madagascar 3 .iso next to the AppImage, or pass an explicit
     path or extracted assets folder:
       ./mad3recomp-x86_64.AppImage /path/to/game.iso
       ./mad3recomp-x86_64.AppImage /path/to/extracted/assets
     (--game_data_root /path/to/game.iso is also accepted.)
     Extracted assets can alternatively live under
     ~/.config/Madagascar3/assets/ or in an assets folder next to the AppImage.
  3. The AppImage verifies the exact default.xex by SHA-256, seeds
     ~/.config/Madagascar3/Madagascar3.toml, input.ini and launcher.ini
     (HUD timers enabled), and stores logs under ~/.config/Madagascar3/logs/
     and saves/shader caches under ~/.config/Madagascar3/user/ (or
     $XDG_CONFIG_HOME/Madagascar3 if XDG_CONFIG_HOME is set).
  4. Modded behavior is applied at runtime, so an unmodified ISO/assets works:
     PC text replacements in all seven languages, story mission skips and
     progression sync, 1.5x run speed, Story > Replay, Minigames menu (with the
     localized Minigames label), Publicity Stunt chains, pause HUD fix, F6
     options menu and F7/F8 HUD timer controls.

The Linux release uses the same feature set as the Windows release; the only
differences are packaging (AppImage vs zip/launcher) and runtime application
of the text/mission-skip patches in place of pre-patched Windows assets.
Xbox/XGI achievements and the runtime achievements overlay are disabled on
both platforms; the in-game Extras > Achievements list keeps all rows.

New in the "Recompiled" build
-----------------------------
1. The main-menu "Press START" prompt now reads "Recompiled" in every language: Dutch ("Druk op START"),
   English ("Press START"), French ("Appuyer sur START"), German ("START
   drücken"), Italian ("Premi START"), Russian ("Нажмите START") and Spanish
   ("Pulsa START"). The two-player hub join prompts ("Player 2 Press START"
   and localized equivalents) are separate strings and remain intact so
   co-op join still makes sense. The window title is "Madagascar 3: The Video
   Game Recompiled".

2. In-game options menu (F6 by default)
   Press F6 while playing to open "Madagascar 3 Recompiled - Options".
   While the menu is open, game input is blocked so menu keys and clicks do not
   reach the game (the game itself is not paused). F6, or the Close button,
   closes the menu.
   It has three sections:

   Players and controllers
     - Player 1 and Player 2 can each be assigned:
         Auto, Keyboard 1, Keyboard 2, Controller 1, Controller 2,
         Controller 3, Controller 4, None.
     - Auto: Player 1 uses Controller 1 when connected, otherwise Keyboard 1.
             Player 2 uses Controller 2 when connected, otherwise Keyboard 2.
     - "Active:" shows the source currently feeding each player.
     - Assignments are saved immediately to input.ini next to the exe.
     - Player 3 and 4 slots were removed from the menu; they stay Auto in
       input.ini and are unused by the game.

   Resolution and display
     - Fullscreen (borderless) checkbox and 960x540 / 1280x720 / 1600x900 /
       1920x1080 / 2560x1440 / 3200x1800 / 3840x2160 window presets apply
       immediately. Window presets only request the output window size; the
       display or window manager may constrain the actual window and they do
       not increase internal render resolution.
     - Render resolution (internal 3D resolution): 854x480, 960x540, 1280x720,
       1600x900, 1920x1080, 2560x1440, 3200x1800, 3840x2160. Select one and
       press "Apply render resolution and restart" (the game restarts itself).
       QHD, 1800p and 4K modes need a high-end GPU. These presets stop at 4K
       UHD; the ReXGlue video-mode settings accept up to 4095 px per axis, and
       supersampling is configured separately. To run native 4K internal
       rendering with 4K output, choose 3840x2160 in both the render-resolution
       and window-size lists and either keep the FPS cap at 30 or turn off
       "Scale internal resolution for high FPS caps": by default the
       high-FPS-cap policy scales the internal guest mode at startup (60 FPS ->
       75%, 2880x1620; 120/240/Unlocked -> 56.25%, 2160x1214 after even
       rounding), and changing the cap live does not change it until restart.
       With scaling disabled, the full chosen render mode is kept at high
       caps, which increases GPU load. Higher caps still present at the
       configured output size. Borderless fullscreen uses the selected
       display's desktop mode; a windowed 3840x2160 preset requests a
       3840x2160 window, which the display or window manager may constrain.

   Graphics and shaders (optional improvements)
     - Anisotropic filtering: 1x, 2x, 4x, 8x, 16x (applies immediately).
     - FXAA post-processing shader: Off, FXAA, FXAA Extreme (on restart).
     - Supersampling render scale: 1x or 2x (on restart; 2x is demanding).
     - Dither presentation: on/off (applies immediately; reduces banding).
     - FPS cap: 30 / 60 / 120 / 240 / Unlocked (applies immediately). This
       caps displayed frames only; game simulation stays 30 Hz.
     - Scale internal resolution for high FPS caps: on by default; turning it
       off keeps the full chosen render resolution at 60/120/240/Unlocked
       instead of scaling the guest video mode down at startup. Restart
       required; applies to the FPS cap selected at startup.
     A "Save and restart now" button appears when a restart is needed.

3. On-screen tools and speedrun timers (launcher options)
   The launcher has an "On-screen tools and speedrun timers" section with
   three checkboxes, saved to launcher.ini and read by the game at startup:
     - FPS counter: live frame rate at the top-left (green at 29+, yellow
       25-28.9, red below 25).
     - RTA timer: real time since the timer started/reset (top-right).
     - IGT timer: in-game time that pauses while a loading screen is active.
   Timers start running when the game boots and keep running in menus and
   gameplay. They are drawn as a non-blocking overlay without stealing input.
   Below one hour they display MM:SS.mmm; past one hour they display
   H:MM:SS.mmm (for example 1:02:03.456).
   Controls while playing:
     - Keyboard F7, or tap controller Back+Start: pause / resume both timers.
     - Keyboard F8, or hold controller LT+RT for 1 second: reset both timers
       to 00:00.000 and start them running again.
   While Back and Start are held together, or both LT and RT are held together,
   those combos are consumed by the timer handler and not sent to the game.
   The overlay also shows [STOPPED], [LOADING] and the hotkey reminder.
   If no HUD option is enabled, no overlay is added.
   Loading detection reads the Vicious engine's active loading-screen object
   pointer (guest global 0x82814EAC, class id 399 "LoadingScreens" .ls asset)
   once per frame; it logs "MAD3 igt: loading screen started/ended" to
   logs\Madagascar3.log on transitions.
   The timers also reset automatically (both to 00:00.000 and running) when a
   new story is started on a new save file (confirming "Start New Story" at the
   Story kiosk). Continuing an existing story does not reset them.

4. Keyboard support for both players
   Two independent keyboard layouts are built in (see the tables below).
   Two people can play co-op on one keyboard: use Auto, or set
   Player 1 = Keyboard 1 and Player 2 = Keyboard 2 in the F6 menu.
   Mixing is also supported, for example Player 1 = Keyboard 1 and
   Player 2 = Controller 1, or Player 1 = Controller 2 and
   Player 2 = Keyboard 2.

5. "Xbox 360" and "console" replaced by "PC" in the game's visible text
   The autosave warning in all seven languages (English, Dutch, French,
   German, Italian, Russian, Spanish), the platform labels in the loading
   screens, the "Saving content. Please don't turn off your console" message
   (English, Dutch, French, Italian) and the French main-menu wireless
   message now say PC instead of Xbox 360 / x360 / console.

6. Story-mode mission skips (balloon collection, poster races, London mail)
   In Story Mode the following 13 side-event missions are now skipped; the
   game advances straight to the next main story mission:
     Rome:  5 Rome Poster Race, 7 Rome Supply Sprint (balloons),
            9 Rome Supply Sprint Round 2 (balloons)
     Pisa:  15 Pisa Supply Sprint (balloons), 20 Pisa Poster Race,
            22 Pisa Supply Sprint Round 2 (balloons)
     Paris: 29 Paris Poster Race, 31 Paris Supply Sprint (balloons),
            35 Paris Supply Sprint Round 2 (balloons)
     London: 41 London Special Delivery (mail/invitations),
            43 London Supply Sprint (balloons),
            47 London Extra Special Delivery (mail/invitations),
            48 London Supply Sprint Round 2 (balloons)
   Finishing mission 46 (or resuming an old save at mission 47) advances to
   mission 49, skipping 47 and 48; a save already at 48 skips to 49 as well.
   These missions are NOT deleted: they keep their original mission type and
   replayable flags, so they remain playable from the story replay/city-event
   menu. Replaying one from the menu does not change story progression.
   Implementation: the unused Wii-only mission-table column MapIndex_Wii
   (GAM raw 0x1172204, 58 bytes) now holds skip jump counts, and the
   MAP_Mission_AdvanceID script function was rebuilt in place to add that
   jump count to CurrentMission (and sync CurrentMissionID) only while
   MAP_ReplayActive is false. HighestMissionUnlocked, percent complete and
   Profile_Save still run afterward.
   Note: skipped missions do not award story completion scores, so they do
   not count toward 5-star city-event/award progress during that story run.

   End-of-mission dialogue relocation (runtime hooks; no map edits)
   The recompiled executable now relocates the skipped mission's original
   end-of-mission dialogue so it plays when the preceding story mission ends
   (matching the on-screen next-mission text). No map, GAM (beyond the
   mission-skip patch above) or LOC files are modified; the original map
   files remain exact disc bytes. Two hook mechanisms are used:
     - Same-map transitions (skipped missions 15/20/22, 29/31 and 43,
       where P and X are cases of the same map's END switch): the runtime
       redirects the selected P END-switch case to the map's original X
       cinematic case, so X's audio, subtitles and UI callback play unchanged.
     - Cross-map transitions (skipped missions 5/7/9, 35 and 41/47/48):
       P's cinematic is kept, but at VoiceOver stream open the P voice-over
       ids are replaced with the next unskipped mission's original VoiceOver
       ids (extra P slots use a short dummy voice-over), and the localized
       subtitle lookup is substituted with the next mission's text. All
       seven languages' strings are compiled into the executable from the
       original .loc files. For Paris skip 35, the transition is handled at
       the end of Paris Escape (mission 34): the original mission 35 Supply
       Sprint dialogue is replaced by the mission 36 ShowOff briefing, so
       finishing Paris Cowboy Statue (mission 32) still plays the original
       Paris Jail Break briefing rather than ShowOff.
   Earlier map-file patch experiments (cutscene v2 expanded maps, cutscene v1
   same-size maps, BEB replay/grid/callback/isolation maps) caused hangs,
   black screens or crashes at map load/launch and were all removed; all 12
   map files were restored to their exact original disc bytes.

   Story > Replay menu (runtime hooks; no map or GAM edits)
   The real in-game Story > Replay list is now built at runtime through
   recompiled-code hooks; all map files remain exact original bytes:
     - Only completed story missions are listed (mission row id below the
       save's CurrentMissionID), filtered to the main story missions of each
       city. Poster Races, Supply Sprints, mail deliveries, Escape, Publicity
       Stunt, Circus, Free Roam and Showoff are excluded.
     - A second in-game city-map option named "Minigames" (replacing the old
       Banana Dash city-map shortcut; runtime hook only) opens the same
       selection dialog with each city's Poster Race, Escape, Supply Sprint(s),
       mail delivery/deliveries and Banana Dash entries, so all of those
       missions are playable from the Story city map. The option label is
       patched to "Minigames" in all seven languages using the loc keys
       (0x0513 City Options / 0x5a97 Banana Dash), not English-text matching.
       Minigame launches use replay mode, do not advance story progression, and
       return to the main hub after completion. The Banana Dash promotional
       unlock flags are also forced active at runtime, so the Minigames tile is
       always visible without entering any cheat/promotional code.
     - Rome's list starts with Countryside: Mission 1 and Countryside:
       Mission 2 (missions 0 and 1), followed by Rome: Fireworks, Ultimate
       Set of Tools, The Hose and Big Cheese once completed.
     - Each entry shows the mission's real objective description (from the
       game's own localized Objective_DescriptionText strings) instead of the
       generic helper text. The description box is repainted by the host
       overlay so longer descriptions wrap to two lines and stay readable.
     - The top-left Score (Stats) rating panel is hidden in the replay menu.
     - Replaying a mission launches it in replay mode (MAP_ReplayActive) and
       never advances story progression.
     - Finishing a replayed mission returns to the main hub (the BEB main
       menu map) after the results/continue step instead of reloading or
       restarting the mission level. MAP_ReplayActive is cleared on return so
       continuing Story Mode afterwards behaves normally. Restarting a replay
       mid-mission from the pause menu still reloads the mission.
   Story menu city selection allows every city up to and including the save's
   current city; later cities stay locked for all city options (including
   Free Roam and Publicity Stunt).
   Original backups of the unmodified assets are in
   Temp\opencode\mad3_original_assets\Maps_full\.

7. In-game achievements (Xbox achievements disabled)
   The in-game Extras > Achievements menu lists every achievement row (the
   previous runtime row filtering was removed), including the city-event,
   Poster Race, Supply Sprint and mail-delivery achievements playable through
   the Minigames menu. Xbox/XGI achievement integration is disabled: the
   XGIUserWriteAchievements request (sub_822C1188) is bypassed, so there are
   no Xbox achievement unlock toasts, no Xbox achievement save file writes,
   and the ReXGlue achievements overlay is unbound (no hotkey; F7/F8 remain
   the MAD3 HUD timer controls).

8. Fixed 30 Hz game speed, frame-rate-independent (FPS cap option)
   The game simulation now runs at a fixed real-time 30 Hz pace, independent
   of rendered frame rate (runtime hooks; no game data or map edits):
     - guest VSync/vblank limiting is disabled (gpu.vsync is forced off at
       runtime) so the game's own 30 fps vblank limiter cannot pin rendering
       to 30 fps even when Unlocked is selected;
     - every frame loop (gameplay/main, loading screens and title/movie
       screens) runs its update section from a real-time 30 Hz accumulator
       with fixed 1/600 s engine delta units (20 per tick, matching the
       original 30 fps delta);
     - below 30 fps: several full update passes run in the same rendered
       frame, so movement, physics, animation and timers do not slow down;
     - above 30 fps: spare rendered frames skip the update section, so the
       game does not speed up; in the main loop and the gameplay screen
       loops the 3D world is only redrawn once per 30 Hz simulation tick and
       the remaining display frames re-present the same finished front
       buffer, so the FPS cap/unlocked rate works even in heavy missions
       where redrawing the 3D scene every display frame would otherwise be
       GPU-bound below the requested cap;
     - loading hitches and alt-tab pauses resume cleanly at normal pace.
   The launcher and F6 menu expose an FPS cap with choices 30, 60, 120, 240
   or Unlocked (saved as gpu.frame_limit in Madagascar3.toml). Default is 30.
   The cap limits rendered/presented frames only; simulation remains 30 Hz.
   For high caps and Unlocked the console video mode reported to the game is
   scaled down at startup (60 -> 75% width/height, 120/240/Unlocked -> 56.25%)
   so the 3D mission renderer fits between the 30 Hz unique frames without
   lowering the simulation rate; 30 keeps the full configured render mode.
   Turn off "Scale internal resolution for high FPS caps" in the F6 menu or
   launcher (or add scale_internal_resolution_for_fps = false under [mad3] in
   Madagascar3.toml) to keep the full configured render mode at high caps;
   this increases GPU load. Changing the cap after startup keeps the
   resolution chosen at launch.
   Performance defaults: Vulkan renderer, 854x480 internal 3D resolution,
   1280x720 window, 1x anisotropic filtering, FPS cap 30, guest VSync off.
   Higher render resolutions or higher FPS caps need a correspondingly faster
   GPU; Unlocked renders as fast as the machine allows.
   The earlier OBS performance mode has been removed from the launcher and
   game because it did not stop recording slow-downs; no OBS detection or
   automatic OBS overrides remain.

9. Replay, Circus and London story tweaks (runtime hooks; no map edits)
   - Replay objective reset: when a mission is launched from the real
     Story > Replay menu, its two mission-objective counters are zeroed first
     (the same slots the pause-menu Restart clears), so a replayed mission
     starts fresh instead of already complete. The F6 options menu's old
     Replay tab was removed; use the in-game Story > Replay list.
   - Circus menu city gating: the main-menu Circus kiosk now follows story
     progress like the Story/Replay city pips (Rome available from the start,
     each later city once the previous city is finished). The built-in
     "always unlocked" override is neutralised at runtime.
   - Two-section Publicity Stunt: selecting Publicity Stunt from the Story
     city map now starts the ShowOff/decorate map first (Marty & Gloria) and
     then continues into the Publicity Stunt map (Alex & Melman) for all four
     cities. Both sections stay in replay mode and do not advance story
     progress.

10. Character run speed boost (x1.5, disabled in Publicity Stunts and Escape)
   The playable characters normally run at 1.5x movement speed. The boost is
   switched back to the original 1.0x walking speed ONLY during the
   two-section Publicity Stunt events (ShowOff/decorate + stunt map) in all
   four cities and during the four Escape-from-Dubois missions. Every other
   mission and hub/menu uses 1.5x.
   The character movement scalar ("movescale", the BipedController variable
   assigned through the script VM's property-10 nodes) is controlled by
   updating the runtime Float 1.0 literals in the deserialized GAM
   character-state script objects when each map loads. No map, GAM file, LOC
   or other asset file is modified; the GAM file retains its original hash.
   Swimming, vehicles, AI Zoosters and scripted/cinematic movement are not
   affected.

Keyboard controls
-----------------
Keyboard 1 (left/center of the keyboard)
  Move                 W A S D
  A (jump / select)    Space
  B (back)             Backspace or ' (apostrophe)
  X                    Q
  Y                    E
  Left shoulder        1
  Right shoulder       3
  Left trigger         R
  Right trigger        V
  Start                Enter (Return)
  Back                 Tab
  Left stick press     Left Shift
  Right stick press    Left Ctrl
  Camera (right stick) T (up), G (down), F (left), H (right)

Keyboard 2 (arrow keys / right side of the keyboard)
  Move                 Arrow keys
  A (jump / select)    Right Ctrl or NumPad 0
  B (back)             Right Shift or NumPad 1
  X                    Delete or NumPad 4
  Y                    Page Down or NumPad 5
  Left shoulder        Home or NumPad 7
  Right shoulder       Page Up or NumPad 9
  Left trigger         Insert or NumPad 8
  Right trigger        End or NumPad 6
  Start                / (slash) or NumPad +
  Back                 . (period) or NumPad -
  Left stick press     , (comma) or NumPad *
  Right stick press    ; (semicolon) or NumPad /
  Camera (right stick) I (up), K (down), J (left), L (right)

Controllers and two-player co-op
--------------------------------
Controller and keyboard input use the game's two player slots:
  - Player 1 = user 0, Player 2 = user 1. Player 3 and 4 slots were removed
    from the launcher and F6 menu; input.ini keeps p3 = auto and p4 = auto.
  - Controller 1..4 are the controllers known to the SDL3/XInput runtime
    (Xbox/XInput pads by their XInput slot; other pads in connection order)
    and can be assigned to Player 1 or Player 2.
  - With the default Auto assignment: two controllers map to Players 1 and 2;
    one controller maps Player 1 and Keyboard 2 maps Player 2; no controllers
    maps Keyboard 1 to Player 1 and Keyboard 2 to Player 2.
  - In the hub, the second player joins at "Player 2 Press START".
  - To give a controller to Player 2 while Player 1 uses the keyboard, set
    Player 1 = Keyboard 1 and Player 2 = Controller 1 in F6 or the launcher.

Settings and files
------------------
  Madagascar3Launcher.exe  Pre-launch launcher: disc ownership check, all F6
                           settings, HUD/speedrun timer toggles and Play button.
  Madagascar3.toml         Window, render resolution, renderer, display and
                           graphics options. The launcher and F6 menu write
                           changes here.
  input.ini                Player-to-input assignment, written by both menus.
  launcher.ini             Cached disc path / verified executable offset plus
                           the launcher HUD options (fps_counter, rta_timer,
                           igt_timer). It contains no game data.
  user\                    Saves and shader caches (kept from previous runs).
  logs\                    Madagascar3.log, including a "MAD3 perf:" line every
                           five seconds (fps, ms/frame, frame count) and
                           "MAD3 igt: loading screen started/ended" lines.
  assets\                  Game data extracted from the disc.

Command-line examples:
  Madagascar3.exe --ui.fullscreen=true
  Madagascar3.exe --ui.window_width=1600 --ui.window_height=900
  Madagascar3.exe --ui.video_mode_width=960 --ui.video_mode_height=540
  Madagascar3.exe --gpu.driver=d3d12
  Madagascar3.exe --mad3.scale_internal_resolution_for_fps=false

Requirements and performance notes
----------------------------------
64-bit Windows 10/11 and a Vulkan-capable graphics driver (the default) or
Direct3D 12. The diagnostic measurements on this PC (AMD integrated Radeon
graphics, 1920x1080 60 Hz display):
  - Direct3D 12, 1280x720 internal, 1600x900 window: about 20-22 fps in hub;
    GPU pinned around 98%; CPU about 1.3 logical cores busy.
  - Vulkan, 1280x720 internal, 1600x900 window: about 20-21 fps; GPU ~96%.
  - Vulkan, 960x540 internal, 1600x900 window: borderline, about 25-30 fps;
    GPU ~96%. Not chosen as default.
  - Vulkan, 854x480 internal, 1600x900 window, default filtering: 30.0 fps
    through title, hub, Story Mode cutscene and Story Mode gameplay (one
    loading sample excepted); GPU about 85% hub, 89% single-player Story Mode.
  - A 640x360 request was clamped to 640x480 and caused 4:3 black bars, so
    854x480 is the lowest correct 16:9 mode.
The fps values above come from the game's MAD3 perf log; GPU percentages were
measured separately with Windows performance counters.

Testing status
--------------
Tested earlier by the user:
  - language selection, title, save slots, hub, Story Mode intro/tutorial and
    Story Mode gameplay with 3D rendering, audio and keyboard input;
  - two-player split-screen Story Mode using a temporary simulated second
    controller on user 1 (removed afterwards);
  - the launcher, ISO verification, F6/launcher settings and the first round
    of PC text replacements;
  - the baked-in RECOMPILED logo patch looked janky and was removed;
  - OBS mode (later removed) helped while OBS was open but not while
    recording.

Latest changes - offline checks only:
  - the final game executable, launcher and resources compile and link with
    the release preset;
  - ALL 12 maps are restored to exact original disc bytes (BEB SHA-256
    377FFE9A68D890860F95D5F1F83573F4DD851E1D6FF7B5827D29A7C6C04B3713);
    GAM is the known-good mission-skip build SHA-256
    FF66E41712CD6DFF6711B0B645A1F4441B729EBD5CA9101688AD0F383D6EC2AC;
  - Player 3/4 slots were removed from the launcher and F6 menu; input.ini
    writes p1/p2 from the two-player UI and p3/p4 as auto;
  - 18 patched .loc archives keep original payload lengths; visible
    "console", "Xbox 360" and "x360" text is gone; the main-menu "Press START"
    prompt reads "Recompiled" in all seven languages;
  - direct Madagascar3.exe launches verify launcher.ini and re-hash the exact
    default.xex from the verified ISO (missing/changed ISO shows "Game disc
    required" and exits before boot);
  - OBS mode, OBS detection and OBS launch flags are removed from both the
    launcher and the game;
  - launcher HUD checkboxes write fps_counter/rta_timer/igt_timer to
    launcher.ini; the game adds the non-blocking HUD dialog, F7/F8 and
    Back+Start controls, and reads the loading-screen pointer for IGT;
  - the GAM mission patch was verified offline: raw diff is limited to the
    58-byte MapIndex_Wii column and the MAP_Mission_AdvanceID function slot;
    the patched archive round-trips to the same raw and size;
  - runtime tests: 14-cell grid crashed BEB load; safe completed-only callback
    + DebugFlags loaded and listed completed missions but crashed on launch
    (sub_820A1810); cap-5 build crashed BEB load; all-cities unlock exposed
    fresh-save cities/Free Roam crashes; original-callback isolation build
    booted but showed no replayable missions. All BEB replay patches removed;
    original BEB replay behavior restored;
  - cutscene v1 same-size maps also crashed loading CE5E (Ultimate Set of
    Tools), confirming no map-file script patch is safe with the current
    serializer/relocator; all maps restored original;
  - dialogue relocation and replay-all remain pending a recompiled-code /
    VM-hook implementation; current build has original maps, GAM mission
    skips, HUD/timers with LT+RT reset, in-game achievements list, ISO guard, Press
    START text and original logo.

Technical notes
---------------
Recompiled module: 16,336 PowerPC functions, 72 generated C++ translation
units. Host additions: input_router.cpp (custom XAM input routing for two
visible players, two keyboard layouts and input.ini), recompiled_overlay.cpp
(ImGui F6 dialog), hud_overlay.cpp (FPS counter, RTA/IGT speedrun timers and
loading-screen sampling), direct-launch disc ownership guard in main.cpp, and
launcher\launcher.cpp (Win32 launcher with options, ISO ownership verification,
HUD toggles, FPS cap selection and launch). Madagascar3_hooks.cpp applies the
fixed-30-Hz simulation pacing hook and other runtime fixes; in-game awards
remain in the original game state while Xbox/XGI achievement writes are disabled.
The Linux AppImage build uses the same host sources; it applies the PC text
replacements (all seven languages), mission skips and 1.5x speed at runtime
when booting your own ISO or extracted assets (see README_LINUX.txt). The
AppImage's bundled SDL3 3.4.14 is rebuilt with Linux HIDAPI (hidraw/libudev and
libusb) and preserves the Wayland/X11/ALSA/PulseAudio/PipeWire/Vulkan backends
and max GLIBC 2.38. In-game
validation on Linux (Italian, 2026-12-31) confirmed the runtime text
replacements, movescale scan, Minigames label key patch, pause HUD fix and
disabled Xbox achievement writes. Built with ReXGlue SDK 0.16.1, Clang 23.1.7
and Windows SDK 10.0.26100. Story mission skip patch is stored in
assets\Games\0000000100000001.gam; all assets\Maps\*.map files are original.

This project is not affiliated with or endorsed by DreamWorks, Activision,
Bandai Namco, D3 Publisher or the original developers. All game content
belongs to its respective owners.
