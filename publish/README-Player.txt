NC2 - PC INSTALL
===========================================

This installer builds the game for your PC from YOUR OWN copy of the game disc.
Nothing is downloaded and nothing leaves your computer. No game files are included here.

WHAT YOU NEED
  - Windows 10 or 11, 64-bit
  - A graphics card (or integrated graphics) that supports Direct3D 11. Keep your graphics driver up to date.
  - A few GB of free disk space while installing (the unpacked disc and the build)
  - Your game: Nightmare Creatures II, the Dreamcast version, as a disc dump (a folder holding a .gdi file and its track files) of a disc you own

HOW TO INSTALL
  1. Unzip this whole folder somewhere (for example into D:\NC2).
  2. Double-click "NMCII Launcher".
  3. Press Browse and choose the folder that holds your game's .gdi file (the launcher finds the .gdi inside it by itself).
  4. Press Install and read the messages. It takes from about ten minutes to half an hour:
     the game is unpacked and built for your PC during this step. Please leave the window open.
     One folder, NMCII, is made next to the zip you downloaded (not inside the unzipped folder). Everything is in it:
       bin                the game itself
       game               your game's own files, unpacked from your disc, and its CD sound tracks (about 230 MB, in game\cdaudio)
       save               your saved games (the memory card)
       logs, screenshots  messages for bug reports, and the pictures you take
  5. When it is done a shortcut called NMCII appears on your desktop, the unzipped download folder removes itself,
     and the launcher opens again from inside the NMCII folder with a Play button.
  Use the desktop shortcut (it opens the launcher) and press Play.
  The install also keeps the build tools in NMCII\tools (a few hundred MB), so the launcher can update the game later without your disc.

UPDATING (from version 0.7.2)
  When the launcher opens it asks the project's GitHub release page whether a newer version exists (one small request; nothing about you is sent).
  If there is one, the big button says UPDATE. Press it, read the message, press OK and keep the window open (about ten minutes to half an hour):
  it downloads a small file, puts the new files in place and rebuilds the game on your PC. Your saves and settings are kept and your disc is not needed.
  When it says Updated, the button says PLAY again. "Play anyway" starts the game without updating. "Check updates" asks again.
  Downloaded NMCII-Update.zip by hand? Press "Update file..." and choose it (leave it zipped).
  Installs of 0.7.0 and 0.7.1 cannot update themselves (they did not keep the build tools): run the full NMCII-Setup.zip once. Your saves stay.

CONTROLS
  Keyboard and controllers work. The buttons are matched by position and can be changed: open input.cfg in the NMCII folder with Notepad.
  Esc (or the View button on a controller) opens the menu: options (volume, fullscreen, resolution, 30 or 60 fps, upscaling, anti-aliasing, rumble), take a screenshot, return to the game, exit.
  F11 = fullscreen, F12 = save a picture (pictures go in the "screenshots" folder).
  A controller's Share button (Capture on a Switch pad, touchpad press on a PlayStation pad) and the "Take Screenshot" line in the Esc menu do the same.
  The game was made for 30 frames a second. 30 is the default, because at 60 the game's own logic misbehaves in a few places.
  Your display choices are saved in display.cfg next to the game; delete that file to go back to the defaults.

IF SOMETHING GOES WRONG
  The window stays open and says which step failed (press Details to see the messages). The messages are also saved in
  logs\install.log (logs\update.log for an update) inside the NMCII folder - send that file if you ask for help.
  When you play, the game writes logs\run.log in the same folder.

REMOVING IT
  Delete the NMCII folder and the desktop shortcut. Nothing else is installed on your PC.
  To install again, unzip a new download and run the launcher: it finds the existing NMCII next to it, and your saves stay.

YOUR FILES
  Your disc dump is only read and never changed. The installer copies the game's files and its CD sound tracks from it into the NMCII folder on your PC.
  The program does not contain the game: it is built from your copy on your own PC.
  Keep the installed folder to yourself: it holds files made from the game.
  This project is not connected to the owners of the game.
