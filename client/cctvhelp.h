/* cctvhelp.h - the pages of mellagui-cctv's help (F1; wlhelp.h). A new feature of the program needs its line here. Included once, by mellagui-cctv.c. */
#ifndef MELLAGUI_CCTVHELP_H
#define MELLAGUI_CCTVHELP_H

#include "wlhelp.h"

static const char *const CH_WELCOME[] = {
    "# What this is",
    "Live pictures of the network cameras in your home (the kind the iCSee app uses). The program talks to the cameras directly: nothing leaves your own network.",
    "# The window",
    "- The buttons at the left: all cameras, one of them by its number, add a camera, the folder of pictures, share, this help. Connect again shows when a camera is lost.",
    "- The buttons at the right: save a picture, record, sound, talk, positions, the memory card and Settings. Rest the pointer on a button to read what it does.",
    "- Many of them work only when one camera is shown alone: click its picture or press its number.",
    "# To start",
    "|+|Add your first camera.",
    "|F1|These pages.",
    "|Ctrl+Q|Quit. Alarms and a running timelapse go on without the window.",
};

static const char *const CH_ADDING[] = {
    "# A new camera",
    "Press + or the button with the plus. Give it a name without spaces, its address, user and password.",
    "|Find|Looks for cameras on your network and lists their addresses.",
    "|Test|Tries the login once.",
    "|Save|The camera is there at once.",
    "# Changing and removing",
    "Right click a camera's picture or its number button.",
    "|E|Edit the camera shown alone.",
    "|Delete|Remove it. Its recordings stay.",
    "# A refused password",
    "A camera that refuses the login is not asked again by itself, because cameras lock an account after a few wrong tries. Correct the password, or press R to try once more. A lost connection is made again by itself.",
    "# Where it is kept",
    "The list is in .config/mellagui/cctv.conf in your home folder. The passwords are written there as they are; only your own user can read the file.",
};

static const char *const CH_WATCHING[] = {
    "# All or one",
    "|Click, 1 to 8|One camera alone, with its full size picture.",
    "|Esc, 0|Back to all of them.",
    "|M|The camera's sound on or off.",
    "|TV button|One camera alone: its picture on an Android TV box or a Chromecast at home, with its sound, a few seconds behind. Press it again for Stop showing; closing the window stops it too. A firewall must let the TV reach port 8390 of this computer.",
    "|R|Connect again.",
    "# Moving the camera",
    "Hold an arrow key, or press on the round pad in the corner of the picture. The camera moves while it is held.",
    "# Zoom",
    "The zoom is only for your eyes: what is recorded stays whole.",
    "|Wheel, = and -|Closer and further. PgUp and PgDn do the same.",
    "|Drag|Move about in a zoomed picture. Shift with the arrows does the same.",
    "|Home, Esc|The whole picture again.",
};

static const char *const CH_SAVING[] = {
    "# Pictures and video",
    "They are saved in full size into the CCTV folder of your home folder. With one camera alone only that one is saved, else every camera that shows a picture.",
    "|S, Space|Save a picture.",
    "|V|Start and stop recording.",
    "|O|Open the folder.",
    "# Sharing",
    "|H|Makes a copy of the last video that Facebook and other sites accept. The new file has share in its name. It takes about as long as the video lasts.",
};

static const char *const CH_TOOLS[] = {
    "These need one camera alone.",
    "# Positions",
    "|P|A row of four positions at the bottom of the picture.",
    "|Set here|Remembers the present view. Shift with 1 to 4 does the same.",
    "|1 to 4|The camera goes there (while the row is open).",
    "# Talking",
    "|T|Opens the talk panel. Closing it also ends the talking.",
    "|Space, Enter|Talk and stop: the camera's loudspeaker gives out your microphone.",
    "|1 to 9|Play a sound on the camera: Meow, Bell, Whistle and others.",
    "- The slider sets how loud the camera's loudspeaker is (also on the Camera page of the settings).",
    "- Your own sound files go into the folder that the Folder button opens.",
};

static const char *const CH_SETTINGS[] = {
    "# One card with pages (C)",
    "Show one camera alone and press Settings. The pages are listed at the left; choose with the pointer, the arrows or 1 to 6.",
    "|Picture|Upside down, mirrored, the night picture and the lamp (N opens it).",
    "|Detection|Movement, person, following what moves, and how sensitive. Person also switches Movement on.",
    "|Alarms|What happens when the camera notices something (L opens it).",
    "|Arrivals|The path that tells who is leaving and who is arriving.",
    "|People|The people the program knows by their pictures, and the sound for each.",
    "|Camera|Set its clock, restart, edit or remove it, the speaker's volume, timelapse, patrol, a card on the desktop.",
    "Picture and Detection are written into the camera itself.",
    "# Timelapse",
    "A picture every 10 seconds, minute or 10 minutes, made into a video when you press Stop. It goes on when the window is closed.",
    "# Patrol",
    "The camera goes round the positions set with P (at least two). Only while the window is open.",
    "# Desktop card",
    "Show a card puts the live picture on the desktop. Drag it to move it, pull an edge to resize it, double click it to open the cameras with this one shown.",
    "With the pointer on the card, arrows show in the corner of its picture: hold one to turn the camera.",
    "Its right button menu: Pause (the camera is let go, the last picture stays), Sound on / off, Take a picture, Record / Stop recording, Fill the card (or show the whole picture), Connect again, Open Cameras, Close (until the next login) and Take this card off the desktop (for good).",
    "# Adding a person",
    "|Add person|Write the name, then choose a video or a picture with that person alone. The list begins in the folder of your recordings.",
    "|Add more|Further files of somebody who is known: other clothes, with and without a hat.",
    "|Pictures|Opens the person's folder. Delete there what is blurred or shows somebody else; deleting the folder forgets the person.",
    "The program cuts out up to six faces of each file. A long video takes a while.",
};

static const char *const CH_ALARMS[] = {
    "# What an alarm does",
    "Settings, page Alarms (L). These happen when the camera itself notices movement or a person.",
    "|Notification|A message on the screen, at most one a minute.",
    "|Record|Video until 30 seconds after the movement ends.",
    "|Sound|A sound on the camera's loudspeaker, at most once a minute.",
    "|Smart home|A scene when the movement begins.",
    "|When quiet again|A scene after two quiet minutes.",
    "|Lamp at night|The camera's own lamp, for a person between sunset and sunrise, until two minutes after the last one; then it is as before. A message says when it is switched on. Needs Movement and Person on (page Detection).",
    "A message about an alarm that also plays a sound names the sound.",
    "# Good to know",
    "- Alarms are watched by a process of its own, so the window may be closed. The computer must be on and you logged in.",
    "- Movement must be switched on in the settings, page Detection.",
};

static const char *const CH_PATH[] = {
    "# Who is leaving, who is arriving",
    "Draw the way people walk between your door and the way out. The computer then watches that camera all the time and tells which way somebody goes.",
    "# Drawing the path",
    "Settings, page Arrivals, then Draw the path.",
    "- Drag one side of the path from the door towards the way out.",
    "- Then drag the other side.",
    "- The orange arrow shows leaving, the green one arriving.",
    "- A third drag starts over.",
    "|Swap ends|If the door and the way out are the wrong way round.",
    "|Remove path|Also forgets what each way does.",
    "|Done, Esc|Close. The path is shown only here.",
    "# What each way does",
    "On the page Arrivals, for leaving and for arriving separately: a notification, a sound, a smart home scene.",
    "# Who is arriving",
    "If people are known (Settings, People), their faces are looked for when somebody comes, in the camera's big picture. Arriving or Stranger needs something on.",
    "|Known|Only the person's own sound, no message. Without a sound of their own: nothing.",
    "|Stranger|A face that nobody known has: the message and sound of the row Stranger (those of Arriving, if Stranger has none).",
    "|No face|The message and sound of Arriving.",
    "- The message and the sound wait for the answer: a few seconds, at worst about twenty. The scene of Arriving runs at once.",
    "- It does not always recognise a person, and a stranger who hides their face is not told apart. Not a burglar alarm.",
    "# How it decides",
    "- Arriving: something appears at the far end and moves towards the door.",
    "- Leaving: something goes from the door side all the way to the far end. Stepping out and going back is not leaving.",
    "# Limits",
    "- The sides are straight lines. A sharp bend is not followed well.",
    "- Any large thing that moves counts as somebody.",
    "- It can miss somebody or be wrong. Do not rely on it as a burglar alarm.",
};

static const char *const CH_CARD[] = {
    "# Recordings on the camera's memory card",
    "Show one camera alone and press A.",
    "|Left, Right|The day before and after.",
    "|Up, Down|Choose a recording.",
    "|Enter|Play it here. Nothing is saved to this computer.",
    "|S|Save it into the CCTV folder.",
    "|F|Only recordings of movement.",
    "|R|Read the list again.",
    "|A, Esc|Back to the live picture.",
    "# While playing",
    "|Space, K|Pause and go on.",
    "|Left, Right|20 seconds back and forward.",
    "|PgUp, PgDn|One minute.",
    "|Home|From the beginning.",
    "|M|Sound.",
    "|Esc|Back to the list.",
};

static const char *const CH_KEYS[] = {
    "# Anywhere",
    "|F1|Help.",
    "|+|Add a camera.",
    "|1 to 8|One camera alone.",
    "|0, Esc|All cameras.",
    "|S, Space|Save a picture.",
    "|V|Record.",
    "|O|Open the folder.",
    "|H|Share the last video.",
    "|R|Connect again.",
    "|Ctrl+Q|Quit.",
    "# One camera alone",
    "|Arrows|Move the camera.",
    "|M|Sound.",
    "|P|Positions.",
    "|C|Settings.",
    "|N|Settings: picture and night.",
    "|L|Settings: alarms.",
    "|T|Talk and sounds.",
    "|A|Recordings on the card.",
    "|E, Delete|Edit or remove the camera.",
    "|= and -|Zoom.",
};

static const struct wlhelp_page CCTV_HELP[] = {
    { "Welcome", CH_WELCOME, WLHELP_N(CH_WELCOME) },
    { "Adding cameras", CH_ADDING, WLHELP_N(CH_ADDING) },
    { "Watching", CH_WATCHING, WLHELP_N(CH_WATCHING) },
    { "Saving", CH_SAVING, WLHELP_N(CH_SAVING) },
    { "Positions, talk", CH_TOOLS, WLHELP_N(CH_TOOLS) },
    { "Settings", CH_SETTINGS, WLHELP_N(CH_SETTINGS) },
    { "Alarms", CH_ALARMS, WLHELP_N(CH_ALARMS) },
    { "Leaving, arriving", CH_PATH, WLHELP_N(CH_PATH) },
    { "Memory card", CH_CARD, WLHELP_N(CH_CARD) },
    { "All the keys", CH_KEYS, WLHELP_N(CH_KEYS) },
};
#define CCTV_HELP_N WLHELP_N(CCTV_HELP)

#endif
