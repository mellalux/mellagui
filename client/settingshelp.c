#include "settingshelp.h"

#include <string.h>

struct entry {
    const char *key;                    /* the setting's key, or "@Heading text" */
    const char *arg;                    /* NULL = for any arg of that key */
    const char *title;
    const char *text;
};

static const struct entry table[] = {
    /* ---- Keyboard */
    { "@Keyboard layouts", NULL, "Keyboard layouts",
      "Tick the layouts you want to type in. The ticked ones come first, in the order that Super+Space (or a click on the layout badge in the panel) "
      "switches through them.\n"
      "'active' marks the layout in use right now, ^ moves a layout up in the order. At least one layout stays ticked and at most four can be." },
    { "@Screen magnifier", NULL, "Screen magnifier",
      "Zooms the screen round the pointer so that small things can be read. The point under the pointer stays where it is, so nothing has to be scrolled: "
      "move the pointer to bring another part of the screen under it. The magnifying glass in the panel switches it on and off (a right click on it chooses the zoom), Super+= zooms in (and switches it on), Super+- zooms out (and off at the end)." },
    { "magnifier", NULL, "Magnify the screen", "Switches the magnifier on or off. Screenshots and recordings are not magnified." },
    { "magnifier-zoom", NULL, "Zoom", "How much the screen is magnified, from 125 % to 800 %. The keys Super+= and Super+- step through 125, 150, 200, 300, 400, 600 and 800 %." },
    { "@Microphone", NULL, "Microphone", "The input that programs record from: pick one, set how loud it is, or mute it. It applies at once." },
    { "source", NULL, "Microphone", "The microphone (or other input) that programs such as video calls and recorders use by default." },
    { "source-volume", NULL, "Input level", "How loud the chosen microphone is, from 0 to 100 %." },
    { "source-mute", NULL, "Mute the microphone", "While this is ticked the microphone records silence." },
    { "@Accessibility", NULL, "Accessibility", "Settings that make the computer easier to use with one hand, a slow hand, or no keyboard at all." },
    { "@On-screen keyboard", NULL, "On-screen keyboard", "The keyboard on the screen (Super+K, or the Kbd button in the panel) for a touch screen or when a key is hard to press." },
    { "sticky", NULL, "Sticky keys",
      "Tap Shift, Ctrl, Alt, AltGr or Super once and it stays pressed for the next key, so a shortcut can be typed one key at a time - handy with one "
      "hand or a keyboard that is hard to press.\n"
      "Pressing Shift five times in a row switches this on and off, and so does the key button in the panel.\n"
      "A modifier that waits shows as a see-through key near the top of the screen; its name is bold red while it is locked (tapped twice)." },
    { "repeat-delay", NULL, "Repeat delay",
      "How long a key has to be held down before it starts to repeat, in milliseconds. A smaller number repeats sooner; the change applies to programs "
      "at once." },
    { "repeat-rate", NULL, "Repeat rate",
      "How many characters a second a key that is held down repeats once it has started." },
    { "layout-style", NULL, "The layout's button in the panel",
      "How the panel shows the keyboard layout in use.\n"
      "Letters: the code of the layout (US, EE ...). Button: a white button with the country's flag, and the text you choose below beside it. "
      "Flag+code: the button is the flag, with the code written on it. Flag: the button is the flag alone.\n"
      "There are flags for US, Estonia, Germany and Finland. A click switches to the next layout, a right click goes back one." },
    { "layout-label", NULL, "Text beside the flag",
      "On the white button, this says what is written beside the flag: nothing, the short code of the layout (US, EE, DE, FI) or the name of the "
      "language (English, Estonian, German, Finnish)." },
    { "@Top panel", NULL, "Top panel",
      "The buttons at the right of the top panel can be put in any order: press one and hold it until it comes loose, carry it to its place and let "
      "go. Esc puts it back while you carry it.\n"
      "Default order puts all of them back where they were at the start." },
    { "osk-gaze-ms", NULL, "Clicking by looking",
      "With the eye tracker's gaze bubble on (Eyes card), what you look at fills a green bar in the bubble and is clicked when the bar is full: the panel, window buttons, menus, the dock, the launcher and the keys of the on-screen keyboard. This is how long that takes, from 0.3 to 3 seconds. A hidden dock comes out when you look at the bottom middle of the screen." },
    { "gaze-click", NULL, "Clicking in program windows",
      "When this is on, resting your eyes anywhere in a program's window clicks there after the same time, so its buttons and links work too. MellaGUI cannot tell which parts of a window are buttons, so reading something for long can click it. Turn this off to click only the panel, window buttons, menus, dock, launcher and keyboard." },
    { "gaze-zoom", NULL, "Magnify before clicking",
      "The tracker is some centimetres off, so when you rest your eyes in a window, on a title bar or on the panel, the bubble first grows and shows what is under it three times as big. Then look at the thing in the bubble until the green bar is full. Looking away closes the bubble." },
    { "gaze-helper", NULL, "Right click, double click and drag by looking",
      "Look at the middle of the right edge of the screen and three buttons come out. Looked at, one makes the next click a right click, a double click or a drag; looked at again it stays for every click, a third time switches it off. A drag takes hold where you click, the thing follows your eyes, and resting them puts it down." },
    { "access-tab", NULL, "Parts of this page", "General holds sticky keys, the on-screen keyboard and the magnifier; Eye tracker how looking clicks; Buttons the ones at the screen edge." },
    { "gaze-side", NULL, "Screen edge", "Look at the middle of this edge and the buttons come out." },
    { "gaze-keep", NULL, "Always there", "While the gaze bubble is on, the buttons stay at the screen edge. When this is off, they come when you look at the middle of the edge and go when you look away." },
    { "gaze-up", NULL, "Move up", "Puts this button higher on the screen edge." },
    { "gaze-down", NULL, "Move down", "Puts this button lower on the screen edge." },
    { "gaze-del", NULL, "Remove", "Takes this button away. With none left, the three built-in ones come back." },
    { "gaze-add", NULL, "Add a button", "Right click, Double click and Drag change the next click (looked at twice, every click). The others press their keys in the window you are using." },
    { "gaze-key", NULL, "A button for a key", "Write a name and a key combination, such as Ctrl+S or Super+A, and add it." },
    { "gaze-prog", NULL, "A button for a program", "Write a name and the command of a program, such as mellagui-files, and add it." },
    { "gaze-reset", NULL, "The three buttons", "Back to Right click, Double click and Drag at the right edge." },
    { "osk-avoid", NULL, "Windows and the on-screen keyboard",
      "While the on-screen keyboard (Super+K, or the Kbd button in the panel) is open, windows are kept out from under it: maximized windows get "
      "shorter and floating windows it would cover are moved up.\n"
      "When you close the keyboard they go back, unless you moved or resized them meanwhile." },

    /* ---- Pointer */
    { "@Mouse and touchpad", NULL, "Mouse and touchpad", "How the pointer moves and how scrolling feels. Both apply at once." },
    { "pointer-speed", NULL, "Pointer speed",
      "How far the pointer travels for a movement of the mouse or touchpad. 100 % is the device's own speed; lower is slower and more precise." },
    { "natural-scroll", NULL, "Natural scrolling",
      "Scrolls the way a phone does: the content follows your fingers. With it on, two fingers moving down on a touchpad (or the wheel turned toward "
      "you) pull the page down; with it off the page moves the other way, like the classic mouse wheel." },
    { "@Double click", NULL, "Double click", "The longest time between two clicks that still counts as a double click." },
    { "dblclick", NULL, "Double-click time",
      "The longest time between two clicks that still counts as a double click: title bars (maximize), the file manager, the viewer, the editor and "
      "the gadgets all use it.\n"
      "Try it in the box below: two clicks within the time turn it green. Programs that are open already keep their time until they are restarted. "
      "It is saved in the configuration file ([windows] double-click-ms)." },

    /* ---- Desktop */
    { "@Desktop", NULL, "Desktop", "The cards that can sit on the desktop, and the beeps. Each has a shortcut that shows and hides it." },
    { "gadget", NULL, "Clipboard gadget",
      "A card with the history of what you copied (the last 50 texts). Click an entry to use it again; the x deletes one, the bin empties the history. "
      "Super+G shows or hides it, Super+C picks from it with the keyboard." },
    { "sound", NULL, "Sound feedback",
      "MellaGUI's own short sounds: the beeps of sticky keys, a soft \"pok-pling\" when you click an icon in the dock and the click of a screenshot. They are played through the output you choose on the Sound page." },
    { "startup-sound", NULL, "Start-up chime",
      "A short tune of about five seconds when MellaGUI has started: a bouncy mandolin and accordion first, then a warm piano ending. It is made up in code (no sound file), so there is nothing to install; it plays through the Sound page's application output, and tries again for a few seconds if the sound server is not up yet. 'Play now' lets you hear it." },
    { "mixer", NULL, "Volume mixer gadget",
      "A card with the master volume and mute, the list of outputs and one slider for every program that is playing. Super+V shows or hides it." },
    { "sysinfo", NULL, "System monitor gadget",
      "A card with the CPU load (and its history), memory, swap, temperature and the name of the machine and system. Super+S shows or hides it." },
    { "desktop-icons", NULL, "Desktop icons",
      "Shows the files and folders of your Desktop folder (~/Desktop) as icons on the desktop, under all windows. Double-click opens one, a right click gives a menu, "
      "you can drag the icons about, drop them on a folder, drag them into other programs, and drop files from the file manager on the desktop to copy them there. "
      "Switching it off ends the desktop program (the files stay in the folder); the size of the icons is on the Themes page, in Sizes (desktop.icon-size)." },
    { "tom", NULL, "Tom da Cat",
      "Tom da Cat, the cat of the screensaver's room, lives on the bottom edge of the first screen: he sits, walks, runs, hops, washes and sleeps there. He climbs up the sides of "
      "windows (and down again), rides along when you move one and falls when it goes. He is always over the windows (not over a full screen one). "
      "Hold the left button on him to pick him up by the scruff, carry him and let go: he drops, or stays on a window you put him on. Other clicks, and clicks "
      "beside him, go to what is behind. Move the pointer back and forth over him to stroke him: he purrs. Wave it about near him and he may chase it. He "
      "meows and purrs only with Sound feedback on. A dock that comes out under him throws him into the air and he lands on it; when it hides, he drops. A notification gives him a start. While music "
      "plays he moves to its beat and gets up on his hind legs to dance; for that he listens to what the computer itself plays (never a microphone; nothing "
      "is kept). When a battery is nearly empty (the computer's, a mouse's or a keyboard's) he comes to the middle and "
      "says so; stroke him and he leaves you alone for a while. A right click on him brings another Tom (10 at most), shuts him down or shuts down all "
      "of them; the right click menu of the desktop has Start Tom da Cat. This check goes off with the last one, and taking it off sends every Tom away." },
    { "smart", NULL, "Smart home gadget",
      "A card with the smart home devices you pinned: a switch for a plug or a light, open / stop / close for a blind. Pin a device in the Smart home program: "
      "open its view and press \"Show it on the desktop\". Super+H shows or hides the card. The card asks the Smart home program for the state every "
      "15 seconds while it is shown, and a click sends the command at once." },
    { "@Wallpaper", NULL, "Wallpaper", "The picture behind the windows." },
    { "wallpaper", NULL, "Wallpaper file",
      "The path of a PNG, JPEG or PPM picture (~/ is your home folder). Enter or Apply shows it at once; 'Browse...' lets you pick one from a list of "
      "your folders (the same list as every Open dialog); 'No picture' goes back to the plain colours." },
    { "@Workspaces", NULL, "Workspaces",
      "Separate screens full of windows. The panel's numbered buttons, Super+1..8 and Ctrl+Alt+Left / Right go between them." },
    { "workspace-effect", NULL, "How a switch looks",
      "Cards: both screens shrink and pass each other. Slide: only the windows move. Cube: a turning box. Zoom: one flies past, the other comes near. Fade: one melts into the other. None: at once." },
    { "workspaces", NULL, "How many",
      "From 2 to 8. When there are fewer, the windows of the ones that go move to the last one that stays." },
    { "workspace-name-2", NULL, "Names of the workspaces",
      "A name is shown in the overview, when the pointer rests on the panel's button and in a window's right click menu. Press Enter to apply; empty shows the number alone." },
    { "wall-ws", NULL, "Which workspace",
      "All is the picture of every workspace. A number gives that workspace a picture of its own; 'No picture' there goes back to the one of All." },
    { "wallpaper-mode", NULL, "How the picture fits",
      "Fill covers the whole screen and cuts what does not fit; Fit shows the whole picture with bars where it is smaller; Stretch squeezes it to the "
      "screen's shape; Center shows it at its own size in the middle." },

    /* ---- Display */
    { "@Monitors, left to right", NULL, "Monitor order",
      "With several monitors the pointer moves from one to the next in this order. < and > move a monitor one place left or right." },
    { "resolution", NULL, "Resolution",
      "Automatic lets the panel choose its own shape; Preferred is the mode the monitor itself recommends; the others are modes it offers. The screen "
      "changes at once and is remembered. The monitor's own settings (brightness, input ...) are under 'Monitor settings...'." },

    /* ---- Sound */
    { "@Output device (HDMI, analog ...)", NULL, "Output device",
      "A sound card can have several outputs (analog, HDMI, S/PDIF). Choose the one the speakers or the monitor are plugged into; this is how sound over "
      "HDMI is switched on." },
    { "audio-profile", NULL, "Card output", "Which output of the sound card is used (analog, HDMI ...). The change applies at once." },
    { "@Applications (PulseAudio / PipeWire)", NULL, "Playback device", "The sound server's own list of outputs: all programs play to the one you choose." },
    { "sink", NULL, "Playback device", "Where the sound of the programs goes. The volume mixer and the keys act on this output." },
    { "@MellaGUI's own beeps (ALSA)", NULL, "Beeps", "The device that plays MellaGUI's own sounds: the beeps of sticky keys, the dock click, the screenshot click and the start-up chime." },
    { "audio-out", NULL, "Beep device",
      "The ALSA device for MellaGUI's own sounds. 'System default' follows the sound server, wherever it plays (speakers, a Bluetooth speaker, headphones).\n"
      "A chosen card is only used while it is also the card of the sound server's own default output; when you switch the server to another card (say a "
      "Bluetooth speaker connects), the sounds follow it instead of playing into a monitor nobody listens to." },

    /* ---- Screen lock */
    { "@Screen lock", NULL, "Screen lock",
      "A password or PIN that locks the screen: Super+L, the power menu, or the idle time below. The secret is kept only as a salted hash. "
      "To change anything on this page you must first give the current secret.\n"
      "The two times below are used only while the screensaver is off. With the screensaver on, its page decides when the screen locks and sleeps." },
    { "@Assistant (Claude)", NULL, "Assistant",
      "Programs of MellaGUI that can ask Claude (an AI made by Anthropic): the Server program explains its journal, and Chess, Draughts, Gomoku and Reversi can have Claude as your opponent. "
      "Claude gets only what that program sends: the Server program shows you the text and waits for Send; a game sends the position and the moves at each of Claude's turns. "
      "It cannot run anything or change anything on this computer." },
    { "ai-enabled", NULL, "Let programs ask Claude",
      "The master switch. Off (the way it starts), no program offers to send anything anywhere. On, a program may offer it: the Server program shows you exactly what would be sent "
      "(addresses and names blotted out) and waits for you to press Send; in a game, choosing Claude as the opponent is the permission, and each of its moves is a request. Turning it off keeps the key." },
    { "@API key", NULL, "API key",
      "The key that lets the programs ask. Make it at platform.claude.com/settings/keys (Settings > API keys; it starts with sk-ant-); it is not the same as a Claude subscription, and asking costs a little each time. "
      "It is kept in ~/.config/mellagui/anthropic-key, readable by you only, and is never shown again or sent anywhere but to Anthropic when you ask." },
    { "pw", "3", "API key", "Paste the key and press Enter or Save key. A new key replaces the old one. Remove key deletes the file." },
    { "sec-kind", NULL, "Password or PIN", "A password can have any characters; a PIN is digits only (handy on the on-screen keyboard)." },
    { "pw", "0", "Current secret",
      "The password or PIN that is set now. It is needed for every change on this page, so that nobody can change it from an unlocked screen. "
      "Leave it empty while no secret is set." },
    { "pw", "1", "New secret", "The new password or PIN. Leave it empty to keep the present one and change only the other settings." },
    { "pw", "2", "Repeat", "Type the new secret once more, to be sure there is no typing mistake." },
    { "sec-minutes", NULL, "Lock after idle",
      "Lock the screen after this many minutes without keyboard or mouse use. 0 = never. A video that is playing keeps the screen awake.\n"
      "Used only while the screensaver is off; with it on, \"Lock after\" on the Screensaver page decides." },
    { "sec-blank", NULL, "Screen off after",
      "Once the screen has been locked and left alone this long the monitors fade out and go to standby. Any key or mouse movement wakes them. 0 = never.\n"
      "The lock screen in front always follows this time, with the screensaver on or off (while the screensaver runs over the lock, its own \"Monitor sleeps after\" decides)." },
    { "sec-start", NULL, "Lock at start", "Lock the screen as soon as MellaGUI starts - for a computer that logs in by itself." },
    { "user-name", NULL, "Full name", "Opens a terminal with chfn: it asks for your password and then for the name. The login screen shows this name." },
    { "user-pass", NULL, "Password", "Opens a terminal with passwd: the password of your account on this computer, the one the login screen asks for. "
      "The screen lock has a password or PIN of its own (the Security page)." },
    { "face-learn", NULL, "Teach my face", "Looks through the camera for some seconds. Only numbers that describe the face are kept, no pictures. "
      "Teaching again turns face unlock off until you turn it on with your password." },
    { "face-forget", NULL, "Forget my face", "Removes what was learned; the locked screen then opens with the password or PIN only." },
    { "face-toggle", NULL, "Face unlock", "Needs the current password or PIN of the screen lock. Touch a locked computer and the camera looks for you, "
      "at most three times; the first seconds after locking it does not." },
    { "lock-wallpaper", NULL, "Wallpaper on the lock screen",
      "The locked screen shows your wallpaper, blurred and dimmed, behind the clock and the field for the PIN or password. "
      "Switched off - or with no wallpaper chosen - it is plain dark." },
    { "sec-vt", NULL, "Console switch while locked",
      "Lets Ctrl+Alt+F1 ... F12 switch to a text console even when the screen is locked. Leave it off if a console may be logged in: that would "
      "get around the lock." },

    /* ---- Config file */
    { "@Configuration file", NULL, "Configuration file",
      "mellagui.conf holds what the panel does not edit one value at a time: the dock's buttons with their commands, the shortcuts, the colours and the "
      "sizes (the other pages edit parts of it for you). Comments in it are kept.\n"
      "'Edit the file...' opens it in the editor, 'Reload' reads it again at once (Super+Shift+R does the same)." },

    /* ---- Dock */
    { "@Dock", NULL, "Dock",
      "The row of round icons along the bottom edge. The list shows the buttons: ^ and v move one, x removes it, a click on its name edits it. "
      "To add one fill in the name, an icon (a built-in name, theme:NAME for an installed program's icon, or a picture file) and the command, then "
      "press Add (or Update while editing).\n"
      "Commands: @terminal, @run ... are MellaGUI's own; 'a || b' tries a and then b; a program that does not exist is left out." },
    { "dock-enabled", NULL, "Show the dock", "Switches the whole dock off or on. The Launcher (Super+A) still opens all your programs." },
    { "dock-autohide", NULL, "Hide the dock",
      "The dock slides away and comes back when the pointer touches the bottom edge of the screen." },
    { "dock-bg", NULL, "Plate under logos",
      "Logos of installed programs (Firefox, Code ...) have transparent corners; they are put on a round plate like the built-in icons. Light, Dark "
      "or None (no plate). Pictures that fill their whole square never get one." },
    { "dk-icon-size", NULL, "Icon size", "The size of the dock's icons when the pointer is away from them." },
    { "dk-zoom", NULL, "Zoom under the pointer", "How much larger the icon under the pointer becomes (100 % = no zoom); its neighbours grow a little, too." },
    { "dk-gap", NULL, "Space between icons", "The empty space between two icons." },
    { "dk-margin", NULL, "Distance from the edge", "The space between the dock and the bottom edge of the screen." },

    /* ---- Screensaver */
    { "@Screensaver", NULL, "Screensaver",
      "What the screen does when nobody uses the computer. The rule: while the screensaver is on, THIS page decides when the screen starts the saver, "
      "locks and, while it runs, puts the monitors to sleep. Switch the screensaver off and the Lock part of the Security page decides instead "
      "(\"Lock after idle\", \"Screen off after\"). When the lock screen itself is in front, the Security page's \"Screen off after\" decides when the monitors sleep." },
    { "saver", NULL, "Start the screensaver",
      "After the idle time below a full-screen program (falling green code by default) starts. A key, a mouse button or a movement of the pointer ends "
      "it. It does not start over a full-screen window (a film) or the lock screen." },
    { "saver-minutes", NULL, "Starts after", "How many minutes of no keyboard or mouse use pass before the screensaver starts." },
    { "saver-style", NULL, "Screensaver style",
      "Room: the code rains on the walls, the floor and the ceiling of a room with a window, and the camera drifts slowly. Flat: the classic falling "
      "code on a black screen. It applies to MellaGUI's own screensaver (mellagui-matrix) the next time it starts." },
    { "saver-cat", NULL, "A cat in the room",
      "A cat sits on the floor of the room, now and then turns its head, lies down for a while, and its eyes glow when it looks at you. Switch it off "
      "for the plain room. It applies the next time the screensaver starts; the flat style has no cat." },
    { "saver-turtle", NULL, "A turtle in the room (Filip)",
      "Filip, a map turtle, swims slowly through the air of the room as if it were water, lets a few bubbles go now and then, and keeps well away from Tom. "
      "Switch it off for the room without it. It applies the next time the screensaver starts; the flat style has no turtle." },
    { "saver-weather", NULL, "The weather behind the window",
      "The room's window shows the weather outside, as the Weather program last fetched it: clouds, rain with drops running down the glass, snow on "
      "the sill, fog, frost on cold days, and lightning in a thunderstorm. A clear sky when it is off, or when the weather is older than three hours. "
      "It applies the next time the screensaver starts; the flat style has no window." },
    { "saver-meow", NULL, "Tom da Cat meows",
      "When Tom turns his head to look at you, he now and then meows - a sound made by the computer, played through the default sound output at the "
      "volume that is set there. At most once in 25 seconds and not every time he looks. Off by default, because a screensaver that makes a noise is a "
      "surprise. It applies the next time the screensaver starts; it needs the cat and the room style." },
    { "saver-blank", NULL, "Monitor sleeps after",
      "The monitors go to sleep this many minutes after the screensaver started (so with 'Starts after' 5 and 10 here: 15 minutes after the last keyboard "
      "or mouse use). When the lock screen is in front instead of the screensaver, the Security page's \"Screen off after\" decides. The picture fades out slowly first and then the monitors switch off; any key or mouse movement brings it "
      "back, and that touch is not passed on. 0 = never. A video that is playing keeps it awake." },
    { "saver-lock", NULL, "Lock after",
      "That many minutes after the screensaver started the screen is locked (when a password or PIN is set on the Lock part). The screensaver goes on "
      "running over the lock; the first key or touch ends it and shows the password field. 0 = never lock from the screensaver." },

    /* ---- Night light */
    { "@Night light", NULL, "Night light",
      "Makes the whole display warmer (less blue light) in the evening. It works on the monitor's colour tables, so it costs nothing while you work, "
      "and screenshots and recordings keep the true colours.\n"
      "Off never tints, On tints now, Scheduled tints between the two times below. The change fades in over a second or two (half a minute when the "
      "schedule starts it)." },
    { "night-light", NULL, "Night light on or off",
      "Off: no tint. On: warm colours now, until you switch it off. Scheduled: warm between 'From' and 'Until' every day. The shortcut Super+Shift+N "
      "switches between On and Off (and so replaces Scheduled until you choose it again)." },
    { "night-temp", NULL, "Colour temperature",
      "How warm the display gets, in kelvin. 6500 K is the monitor's normal white, 4500 K is slightly warm, 3400 K is the default evening colour and "
      "2000 K is very orange. A change is shown at once while the night light is on." },
    { "@Schedule", NULL, "Schedule",
      "The hours of the day between which a Scheduled night light is on, in 15 minute steps. The time may cross midnight (21:00 until 06:30)." },
    { "night-sun", NULL, "Night light at sunset",
      "At set times uses the two times below. Sunset to sunrise works the times out for every day from the date and where you are (the place chosen "
      "for the smart home with mellagui-smart --place, else the middle of your time zone), so the evenings follow the seasons. Without a known place "
      "the set times are used." },
    { "night-from", NULL, "Night light starts", "The time of day when the Scheduled night light starts to warm the display." },
    { "night-to", NULL, "Night light ends", "The time of day when the Scheduled night light lets the colours go back to normal." },

    /* ---- Clock and calendar */
    { "@Clock and date", NULL, "Clock and date", "How the clock in the panel and on the lock screen is written." },
    { "clock-hours", NULL, "24 or 12 hours", "24 hour (13:45) or 12 hour with AM / PM (1:45 PM)." },
    { "clock-seconds", NULL, "Show seconds", "Adds the seconds to the clock; the clock then changes every second." },
    { "clock-date", NULL, "Date in the panel", "Writes the date next to the time in the panel." },
    { "clock-weekday", NULL, "Weekday", "Puts a short weekday name (Mon, Tue ...) before the date." },
    { "date-format", NULL, "Date format", "How the date is written: day.month.year, year-month-day, month/day/year or with the month's name (10 Nov 2026)." },
    { "@Calendar", NULL, "Calendar", "The calendar that opens from the clock." },
    { "cal-enabled", NULL, "Calendar on click", "A click on the clock in the panel shows a month calendar under it; another click, Esc or a click elsewhere hides it." },
    { "cal-week-start", NULL, "First day of the week", "Whether the calendar's weeks start on Monday or on Sunday." },
    { "cal-remind", NULL, "Reminder before an event", "How many minutes before a timed event the calendar shows a card about it." },
    { "cal-weeks", NULL, "Week numbers", "Shows the ISO week number at the left of every row of the calendar." },

    /* ---- Keys, Colours, Sizes (the controls are lists and forms: help for the whole page) */
    { "@Keyboard shortcuts", NULL, "Keyboard shortcuts",
      "The compositor's shortcuts, ten to a page (< and > turn the page). Click a key name to edit it, x removes it (a built-in one then reads 'none'). "
      "'Record a key...' listens for the next combination (Esc cancels); choose the action with < and > or type it ('exec COMMAND' starts a program) and "
      "press Add (or Update). 'Restore defaults' brings everything back.\n"
      "Super+/ shows the whole list. A few keys cannot be changed: Alt+Tab, Ctrl+Alt+F1..F12 and Print." },
    { "@Colours", NULL, "Colours",
      "The palette of the shell and of MellaGUI's own programs. Pick a colour in the list, then change it with the three sliders or type a #rrggbb "
      "value; Apply sends it, 'Built-in' puts that colour back, 'Restore defaults' all of them. Programs that are already open keep their colours "
      "until they are restarted." },
    { "@Buttons", NULL, "Buttons",
      "The shape and the colours of the round buttons: the dock's and the launcher's icons and the coloured buttons of MellaGUI's own programs. "
      "The row of samples shows the result. Programs that are already open keep their buttons until they are restarted." },
    { "roundness", NULL, "Roundness",
      "How round the buttons are: 100 % makes circles (and pills for the long buttons), 0 % squares, in between rounded squares. It applies to the dock "
      "and the launcher at once." },
    { "@Font", NULL, "Font",
      "The font of all text: the panel, the window titles and MellaGUI's own programs. Text is set in cells of equal width, so only monospace "
      "fonts are listed. The choice is written into the [font] section of the configuration file. This panel changes at once, the shell too; "
      "programs that are already open keep their font until they are restarted." },
    { "font-pick", NULL, "Which font",
      "Automatic: the first well known monospace TrueType font that is installed (DejaVu Sans Mono, Liberation Mono, Noto Sans Mono ...), and the "
      "built-in pixel font when there is none. Built-in pixel font: the 8 x 16 pixel letters MellaGUI always had - sharp, but blocky when big. "
      "Below them are the monospace TrueType fonts found in the system's and your own font folders (regular faces only); they are drawn with smooth edges "
      "at every size. The line of sample text shows the font in use." },
    { "font-ui", NULL, "Labels",
      "Proportional: titles, buttons, menus and messages are set in the proportional font that goes with the one chosen above (DejaVu Sans for "
      "DejaVu Sans Mono), every letter as wide as it is - an i is narrow, an m wide. Monospace: labels use the font above, every letter equally "
      "wide, as in a terminal. Terminals, the editor, tables and text fields are always monospace. With the built-in pixel font there is no "
      "proportional text." },
    { "@Scale", NULL, "Scale",
      "How big everything is on the screen. At 200 % the shell, the panel and every program that knows the scale are drawn twice as large - with the "
      "same sharpness, because they are drawn at the screen's own pixels, not enlarged afterwards. In between (125, 150 %) suits a screen whose pixels "
      "are small but not tiny. It applies to every monitor. A program that does not know the scale yet is enlarged by the shell and looks softer; "
      "restart it after the change." },
    { "scale", NULL, "Scale in percent",
      "100 % is the size MellaGUI always had. The window sizes, the dock and the panel follow at once. The screen keeps its resolution; only the "
      "number of pixels that make a button changes, so a large scale on a small screen leaves little room: the shell never works in less than "
      "640 x 360 pixels." },
    { "theme-buttons", NULL, "Colours of the buttons",
      "Colourful: every button has its own colour, as MellaGUI always looked. One colour: all buttons take the hue of one colour (the choice below) and "
      "keep their own lightness, so a dark button stays dark. Grey: the colour is taken away." },
    { "col-r", NULL, "Red", "The red part of the colour chosen in the list above, from 0 to 255. The colour changes in the preview at once; Apply makes it the shell's colour." },
    { "col-g", NULL, "Green", "The green part of the colour chosen in the list above, from 0 to 255. The colour changes in the preview at once; Apply makes it the shell's colour." },
    { "col-b", NULL, "Blue", "The blue part of the colour chosen in the list above, from 0 to 255. The colour changes in the preview at once; Apply makes it the shell's colour." },
    { "@Sizes in pixels", NULL, "Sizes in pixels",
      "The sizes of the shell: title bars, borders, the panel, the cards, notifications. Each slider shows its name; a * marks a size that is not the "
      "built-in one. A change is sent when you let go of the slider and the windows follow at once. 'Restore defaults' brings the built-in sizes back." },
};

static const struct entry *find(const char *key, const char *arg)
{
    const struct entry *any = NULL;
    for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
        if (strcmp(table[i].key, key))
            continue;
        if (table[i].arg && arg && !strcmp(table[i].arg, arg))
            return &table[i];
        if (!table[i].arg)
            any = &table[i];
    }
    return any;
}

bool settings_help(const char *key, const char *arg, const char **title, const char **text)
{
    const struct entry *e = find(key, arg);
    if (!e)
        return false;
    *title = e->title;
    *text = e->text;
    return true;
}

bool settings_help_known(const char *key, const char *arg)
{
    return find(key, arg) != NULL;
}
