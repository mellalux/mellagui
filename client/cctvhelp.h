/* cctvhelp.h - the pages of mellagui-cctv's help (F1; wlhelp.h). A new feature of the program needs its line here. Included once, by mellagui-cctv.c. */
#ifndef MELLAGUI_CCTVHELP_H
#define MELLAGUI_CCTVHELP_H

#include "wlhelp.h"

static const char *const CH_WELCOME[] = {
    "# What this is",
    "Live pictures of the network cameras in your home (the kind the iCSee app uses). The program talks to the cameras directly: nothing leaves your own network.",
    "# The window",
    "- The buttons at the left choose what is shown: all cameras, one of them by its number, add a camera, the folder of pictures, connect again, this help.",
    "- The buttons at the right do something with it. Rest the pointer on a button to read what it does.",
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
    "# Night",
    "|N|The night picture and the lamp. What a choice does depends on the camera.",
    "# Talking",
    "|T|Opens the talk panel. Closing it also ends the talking.",
    "|Space, Enter|Talk and stop: the camera's loudspeaker gives out your microphone.",
    "|1 to 9|Play a sound on the camera: Meow, Bell, Whistle and others.",
    "- The slider sets how loud the camera's loudspeaker is.",
    "- Your own sound files go into the folder that the Folder button opens.",
};

static const char *const CH_SETTINGS[] = {
    "# The camera's settings (C)",
    "One camera alone. The changes are written into the camera itself.",
    "|Picture|Upside down or mirrored.",
    "|Detection|Movement, person, and following what moves. Person also switches Movement on.",
    "|Sensitivity|Low, medium or high.",
    "|Camera|Set its clock from this computer, or restart it.",
    "# Timelapse",
    "A picture every 10 seconds, minute or 10 minutes, made into a video when you press Stop. It goes on when the window is closed.",
    "# Patrol",
    "The camera goes round the positions set with P (at least two). Only while the window is open.",
    "# Desktop card",
    "Show a card puts the live picture on the desktop. Drag it to move it, double click it to open the cameras.",
};

static const char *const CH_ALARMS[] = {
    "# What an alarm does (L)",
    "Show one camera alone and press L or the bell. These happen when the camera itself notices movement or a person.",
    "|Notification|A message on the screen, at most one a minute.",
    "|Record|Video until 30 seconds after the movement ends.",
    "|Sound|A sound on the camera's loudspeaker, at most once a minute.",
    "|Smart home|A scene when the movement begins.",
    "|When quiet again|A scene after two quiet minutes.",
    "A message about an alarm that also plays a sound names the sound.",
    "# Good to know",
    "- Alarms are watched by a process of its own, so the window may be closed. The computer must be on and you logged in.",
    "- Movement must be switched on in the camera's settings (C).",
};

static const char *const CH_PATH[] = {
    "# Who is leaving, who is arriving",
    "Draw the way people walk between your door and the way out. The computer then watches that camera all the time and tells which way somebody goes.",
    "# Drawing the path",
    "Show one camera alone and press the path button at the right (also in the L menu).",
    "- Drag one side of the path from the door towards the way out.",
    "- Then drag the other side.",
    "- The orange arrow shows leaving, the green one arriving.",
    "- A third drag starts over.",
    "|When leaving|A message, a sound, a smart home scene.",
    "|When arriving|The same, chosen separately.",
    "|Swap ends|If the door and the way out are the wrong way round.",
    "|Remove path|Also forgets what each way does.",
    "|Done, Esc|Close. The path is shown only here.",
    "# How it decides",
    "- Arriving: something appears at the far end and moves towards the door.",
    "- Leaving: something goes from the door side all the way to the far end. Stepping out and going back is not leaving.",
    "# Limits",
    "- The sides are straight lines. A sharp bend is not followed well.",
    "- Any large thing that moves counts. People are not recognised: it cannot tell who it is.",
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
    "|N|Night picture and lamp.",
    "|T|Talk and sounds.",
    "|C|Settings, timelapse, patrol.",
    "|L|Alarms and the path.",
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
