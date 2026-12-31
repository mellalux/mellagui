/* cctvhelp.h - the pages of mellagui-cctv's help (F1; wlhelp.h). A new feature of the program needs its line here. Included once, by mellagui-cctv.c. */
#ifndef MELLAGUI_CCTVHELP_H
#define MELLAGUI_CCTVHELP_H

#include "wlhelp.h"
#include "../src/lang.h"

static const char *const CH_WELCOME[] = {
    "# What this is",
    N_("Live pictures of the network cameras in your home (the kind the iCSee app uses). The program talks to the cameras directly: nothing leaves your own network."),
    "# The window",
    N_("- The buttons at the left: all cameras, one of them by its number, add a camera, the folder of pictures, share, this help. Connect again shows when a camera is lost."),
    N_("- The buttons at the right: save a picture, record, sound, talk, positions, the memory card and Settings. Rest the pointer on a button to read what it does."),
    N_("- Many of them work only when one camera is shown alone: click its picture or press its number."),
    "# To start",
    N_("|+|Add your first camera."),
    N_("|F1|These pages."),
    N_("|Ctrl+Q|Quit. Alarms and a running timelapse go on without the window."),
};

static const char *const CH_ADDING[] = {
    "# A new camera",
    N_("Press + or the button with the plus. Give it a name without spaces, its address, user and password."),
    N_("|Find|Looks for cameras on your network and lists their addresses."),
    N_("|Test|Tries the login once."),
    N_("|Save|The camera is there at once."),
    "# Changing and removing",
    N_("Right click a camera's picture or its number button."),
    N_("|E|Edit the camera shown alone."),
    N_("|Delete|Remove it. Its recordings stay."),
    "# A refused password",
    N_("A camera that refuses the login is not asked again by itself, because cameras lock an account after a few wrong tries. Correct the password, or press R to try once more. A lost connection is made again by itself."),
    "# Where it is kept",
    N_("The list is in .config/mellagui/cctv.conf in your home folder. The passwords are written there as they are; only your own user can read the file."),
};

static const char *const CH_WATCHING[] = {
    "# All or one",
    N_("|Click, 1 to 8|One camera alone, with its full size picture."),
    N_("|Esc, 0|Back to all of them."),
    N_("|M|The camera's sound on or off."),
    N_("|TV button|One camera alone: its picture on an Android TV box or a Chromecast at home, with its sound, a few seconds behind. Press it again for Stop showing; closing the window stops it too. A firewall must let the TV reach port 8390 of this computer."),
    N_("|R|Connect again."),
    "# Moving the camera",
    N_("Hold an arrow key, or press on the round pad in the corner of the picture. The camera moves while it is held."),
    "# Zoom",
    N_("The zoom is only for your eyes: what is recorded stays whole."),
    N_("|Wheel, = and -|Closer and further. PgUp and PgDn do the same."),
    N_("|Drag|Move about in a zoomed picture. Shift with the arrows does the same."),
    N_("|Home, Esc|The whole picture again."),
};

static const char *const CH_SAVING[] = {
    "# Pictures and video",
    N_("They are saved in full size into the CCTV folder of your home folder. With one camera alone only that one is saved, else every camera that shows a picture."),
    N_("|S, Space|Save a picture."),
    N_("|V|Start and stop recording."),
    N_("|O|Open the folder."),
    "# Sharing",
    N_("|H|Makes a copy of the last video that Facebook and other sites accept. The new file has share in its name. It takes about as long as the video lasts."),
};

static const char *const CH_TOOLS[] = {
    N_("These need one camera alone."),
    "# Positions",
    N_("|P|A row of four positions at the bottom of the picture."),
    N_("|Set here|Remembers the present view. Shift with 1 to 4 does the same."),
    N_("|1 to 4|The camera goes there (while the row is open)."),
    "# Talking",
    N_("|T|Opens the talk panel. Closing it also ends the talking."),
    N_("|Space, Enter|Talk and stop: the camera's loudspeaker gives out your microphone."),
    N_("|1 to 9|Play a sound on the camera: Meow, Bell, Whistle and others."),
    N_("- The slider sets how loud the camera's loudspeaker is (also on the Camera page of the settings)."),
    N_("- Your own sound files go into the folder that the Folder button opens."),
};

static const char *const CH_SETTINGS[] = {
    "# One card with pages (C)",
    N_("Show one camera alone and press Settings. The pages are listed at the left; choose with the pointer, the arrows or 1 to 6."),
    N_("|Picture|Upside down, mirrored, the night picture and the lamp (N opens it)."),
    N_("|Detection|Movement, person, following what moves, and how sensitive. Person also switches Movement on."),
    N_("|Alarms|What happens when the camera notices something (L opens it)."),
    N_("|Arrivals|The path that tells who is leaving and who is arriving."),
    N_("|People|The people the program knows by their pictures, and the sound for each."),
    N_("|Camera|Set its clock, restart, edit or remove it, the speaker's volume, timelapse, patrol, a card on the desktop."),
    N_("Picture and Detection are written into the camera itself."),
    "# Timelapse",
    N_("A picture every 10 seconds, minute or 10 minutes, made into a video when you press Stop. It goes on when the window is closed."),
    "# Patrol",
    N_("The camera goes round the positions set with P (at least two). Only while the window is open."),
    "# Desktop card",
    N_("Show a card puts the live picture on the desktop. Drag it to move it, pull an edge to resize it, double click it to open the cameras with this one shown."),
    N_("With the pointer on the card, arrows show in the corner of its picture: hold one to turn the camera."),
    N_("Its right button menu: Pause (the camera is let go, the last picture stays), Sound on / off, Take a picture, Record / Stop recording, Fill the card (or show the whole picture), Connect again, Open Cameras, Close (until the next login) and Take this card off the desktop (for good)."),
    "# Adding a person",
    N_("|Add person|Write the name, then choose a video or a picture with that person alone. The list begins in the folder of your recordings."),
    N_("|Add more|Further files of somebody who is known: other clothes, with and without a hat."),
    N_("|Pictures|Opens the person's folder. Delete there what is blurred or shows somebody else; deleting the folder forgets the person."),
    N_("The program cuts out up to six faces of each file. A long video takes a while."),
};

static const char *const CH_ALARMS[] = {
    "# What an alarm does",
    N_("Settings, page Alarms (L). These happen when the camera itself notices movement or a person."),
    N_("|Notification|A message on the screen, at most one a minute."),
    N_("|Record|Video until 30 seconds after the movement ends."),
    N_("|Sound|A sound on the camera's loudspeaker, at most once a minute."),
    N_("|Smart home|A scene when the movement begins."),
    N_("|When quiet again|A scene after two quiet minutes."),
    N_("|Lamp at night|The camera's own lamp, for a person between sunset and sunrise, until two minutes after the last one; then it is as before. A message says when it is switched on. Needs Movement and Person on (page Detection)."),
    N_("A message about an alarm that also plays a sound names the sound."),
    "# Good to know",
    N_("- Alarms are watched by a process of its own, so the window may be closed. The computer must be on and you logged in."),
    N_("- Movement must be switched on in the settings, page Detection."),
};

static const char *const CH_PATH[] = {
    "# Who is leaving, who is arriving",
    N_("Draw the way people walk between your door and the way out. The computer then watches that camera all the time and tells which way somebody goes."),
    "# Drawing the path",
    N_("Settings, page Arrivals, then Draw the path."),
    N_("- Drag one side of the path from the door towards the way out."),
    N_("- Then drag the other side."),
    N_("- The orange arrow shows leaving, the green one arriving."),
    N_("- A third drag starts over."),
    N_("|Swap ends|If the door and the way out are the wrong way round."),
    N_("|Remove path|Also forgets what each way does."),
    N_("|Done, Esc|Close. The path is shown only here."),
    "# What each way does",
    N_("On the page Arrivals, for leaving and for arriving separately: a notification, a sound, a smart home scene."),
    "# Who is arriving",
    N_("If people are known (Settings, People), their faces are looked for when somebody comes, in the camera's big picture. Arriving or Stranger needs something on."),
    N_("|Known|Only the person's own sound, no message. Without a sound of their own: nothing."),
    N_("|Stranger|A face that nobody known has: the message and sound of the row Stranger (those of Arriving, if Stranger has none)."),
    N_("|No face|The message and sound of Arriving."),
    N_("- The message and the sound wait for the answer: a few seconds, at worst about twenty. The scene of Arriving runs at once."),
    N_("- It does not always recognise a person, and a stranger who hides their face is not told apart. Not a burglar alarm."),
    "# How it decides",
    N_("- Arriving: something appears at the far end and moves towards the door."),
    N_("- Leaving: something goes from the door side all the way to the far end. Stepping out and going back is not leaving."),
    "# Limits",
    N_("- The sides are straight lines. A sharp bend is not followed well."),
    N_("- Any large thing that moves counts as somebody."),
    N_("- It can miss somebody or be wrong. Do not rely on it as a burglar alarm."),
};

static const char *const CH_CARD[] = {
    "# Recordings on the camera's memory card",
    N_("Show one camera alone and press A."),
    N_("|Left, Right|The day before and after."),
    N_("|Up, Down|Choose a recording."),
    N_("|Enter|Play it here. Nothing is saved to this computer."),
    N_("|S|Save it into the CCTV folder."),
    N_("|F|Only recordings of movement."),
    N_("|R|Read the list again."),
    N_("|A, Esc|Back to the live picture."),
    "# While playing",
    N_("|Space, K|Pause and go on."),
    N_("|Left, Right|20 seconds back and forward."),
    N_("|PgUp, PgDn|One minute."),
    N_("|Home|From the beginning."),
    "|M|Sound.",
    N_("|Esc|Back to the list."),
};

static const char *const CH_KEYS[] = {
    "# Anywhere",
    "|F1|Help.",
    N_("|+|Add a camera."),
    N_("|1 to 8|One camera alone."),
    N_("|0, Esc|All cameras."),
    N_("|S, Space|Save a picture."),
    "|V|Record.",
    N_("|O|Open the folder."),
    N_("|H|Share the last video."),
    N_("|R|Connect again."),
    N_("|Ctrl+Q|Quit."),
    "# One camera alone",
    N_("|Arrows|Move the camera."),
    "|M|Sound.",
    "|P|Positions.",
    "|C|Settings.",
    N_("|N|Settings: picture and night."),
    N_("|L|Settings: alarms."),
    N_("|T|Talk and sounds."),
    N_("|A|Recordings on the card."),
    N_("|E, Delete|Edit or remove the camera."),
    "|= and -|Zoom.",
};

static const struct wlhelp_page CCTV_HELP[] = {
    { N_("Welcome"), CH_WELCOME, WLHELP_N(CH_WELCOME) },
    { N_("Adding cameras"), CH_ADDING, WLHELP_N(CH_ADDING) },
    { N_("Watching"), CH_WATCHING, WLHELP_N(CH_WATCHING) },
    { N_("Saving"), CH_SAVING, WLHELP_N(CH_SAVING) },
    { N_("Positions, talk"), CH_TOOLS, WLHELP_N(CH_TOOLS) },
    { N_("Settings"), CH_SETTINGS, WLHELP_N(CH_SETTINGS) },
    { N_("Alarms"), CH_ALARMS, WLHELP_N(CH_ALARMS) },
    { N_("Leaving, arriving"), CH_PATH, WLHELP_N(CH_PATH) },
    { N_("Memory card"), CH_CARD, WLHELP_N(CH_CARD) },
    { N_("All the keys"), CH_KEYS, WLHELP_N(CH_KEYS) },
};
#define CCTV_HELP_N WLHELP_N(CCTV_HELP)

#endif
