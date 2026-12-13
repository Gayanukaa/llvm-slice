/**********************************************************************************************
*
*   rcore_web_host - raylib's platform for a page that hosts it as a WebAssembly module
*
*   The window is a canvas of the page and the graphics device its WebGL 2 context, which the
*   module reaches through the OpenGL ES 3.0 calls it imports. The page gives the module the
*   few things below (web_host_*), and tells it what its user does by calling what the module
*   exports (web_key, web_mouse_move, web_gamepad_button, ...), which the module takes in when
*   it next polls its input.
*
*   A program's loop is the one it writes for a desktop: the page suspends the module where a
*   desktop waits. SwapScreenBuffer (web_host_frame) returns when the page has shown the frame
*   and is ready for the next, and WaitTime (web_host_wait) when the time has passed. The page
*   calls the module's exports only while it is suspended in one of the two, between frames.
*
*   Built by clibs/clibs.sh, which includes this file from rcore.c under PLATFORM_WEB_HOST
*   (clibs/raylib/web-host.patch).
*
**********************************************************************************************/

#include <time.h>

// What the page gives.
extern int web_host_open(int width, int height, int resizable, int highdpi);   // Take the canvas and make its context: 1 when made.
                                                    // A resizable window is the canvas as the page lays it out;
                                                    // any other is width by height, which the page scales to fit.
                                                    // A window of high DPI is drawn at the display's own pixels
extern int web_host_width(void);                    // The window's width in the page's pixels (CSS pixels): its screen
extern int web_host_height(void);
extern int web_host_render_width(void);             // The canvas's width in its own pixels, as it is drawn
extern int web_host_render_height(void);
extern float web_host_scale(void);                  // The canvas's pixels to one of the page's: the display's (its device
                                                    // pixel ratio) for a window of high DPI, else 1
extern void web_host_size(int width, int height);   // Make the window width by height, where it is not the page's to size
extern void web_host_frame(void);                   // Show the frame; returns at the page's next one
extern void web_host_wait(double seconds);          // Returns when the time has passed
extern void web_host_fullscreen(int on);            // Ask for the canvas to fill the screen, or to leave it
extern void web_host_title(const char *title);
extern void web_host_cursor(int captured);          // Ask for the pointer to be captured, or let it go
extern void web_host_cursor_look(int shown, int shape);   // Show the pointer over the canvas as raylib's shape (MOUSE_CURSOR_*), or hide it
extern void web_host_gamepad_vibration(int gamepad, float left, float right, float seconds);   // Shake a gamepad that can be
extern char *web_host_clipboard_text(int *refused); // Returns with the clipboard's text, in memory web_alloc gave; where the
                                                    // browser refused it, sets refused and returns why
extern char *web_host_clipboard_set(const char *text);   // Returns once the clipboard holds text, with NULL; where the
                                                    // browser refused it, with why, in memory web_alloc gave
extern int web_host_open_url(const char *url);      // Open the URL in a tab or window of its own: 1 when opened, 0 where
                                                    // the browser would not, -1 for a URL that is a script (javascript:),
                                                    // -2 for one that is no URL

//----------------------------------------------------------------------------------
// What the page calls
//----------------------------------------------------------------------------------

// The page tells the module what its user did while the module is suspended, which is in
// the middle of a frame's end. What it tells is kept in the order told, and takes effect
// when the frame's input is polled, after the frame before has been closed: so a key that
// went down since the last poll is one pressed in the next frame, as a desktop's is.
typedef enum {
    WEB_KEY, WEB_CHAR, WEB_MOUSE_MOVE, WEB_MOUSE_BUTTON, WEB_MOUSE_WHEEL, WEB_CURSOR_CAPTURED, WEB_FULLSCREEN, WEB_FOCUSED,
    WEB_GAMEPAD, WEB_GAMEPAD_BUTTON, WEB_GAMEPAD_AXIS, WEB_TOUCH, WEB_TOUCH_POINT, WEB_DROP
} WebEventKind;

typedef struct WebEvent {
    WebEventKind kind;
    int a, b, c;            // A key, whether it is down and whether it repeats; a button and whether it is down; a codepoint; a state;
                            // a gamepad, with whether it is there and how many axes it has, or its button and whether it is down, or its axis;
                            // a touch's action and how many points follow it, or a point's id and whether it was lifted; how many files dropped
    float x, y, dx, dy;     // The pointer's place and how far it moved; the wheel's turn; where a gamepad's axis is; where a point is
    char **paths;           // The paths of the files dropped
} WebEvent;

#define WEB_MAX_EVENTS 256

static WebEvent webEvents[WEB_MAX_EVENTS] = { 0 };
static int webEventCount = 0;

// A full queue keeps what it has: the program is not polling, and the oldest news is the
// news it will act on first.
static void WebTold(WebEvent event)
{
    if (webEventCount < WEB_MAX_EVENTS) webEvents[webEventCount++] = event;
}

#define WEB_EXPORT(name) __attribute__((export_name(#name))) void name

WEB_EXPORT(web_key)(int key, int down, int repeat)
{
    WebTold((WebEvent){ .kind = WEB_KEY, .a = key, .b = down, .c = repeat });
}

WEB_EXPORT(web_char)(int codepoint)
{
    WebTold((WebEvent){ .kind = WEB_CHAR, .a = codepoint });
}

// The pointer at (x, y) of the canvas, having moved by (dx, dy). Moves told one after
// another are one move: the place is the last, and the distance their sum.
WEB_EXPORT(web_mouse_move)(float x, float y, float dx, float dy)
{
    if ((webEventCount > 0) && (webEvents[webEventCount - 1].kind == WEB_MOUSE_MOVE))
    {
        WebEvent *last = &webEvents[webEventCount - 1];
        last->x = x;
        last->y = y;
        last->dx += dx;
        last->dy += dy;
    }
    else WebTold((WebEvent){ .kind = WEB_MOUSE_MOVE, .x = x, .y = y, .dx = dx, .dy = dy });
}

WEB_EXPORT(web_mouse_button)(int button, int down)
{
    WebTold((WebEvent){ .kind = WEB_MOUSE_BUTTON, .a = button, .b = down });
}

WEB_EXPORT(web_mouse_wheel)(float x, float y)
{
    WebTold((WebEvent){ .kind = WEB_MOUSE_WHEEL, .x = x, .y = y });
}

// The page captured the pointer, or lost it (Escape, another window).
WEB_EXPORT(web_cursor_captured)(int captured)
{
    WebTold((WebEvent){ .kind = WEB_CURSOR_CAPTURED, .a = captured });
}

// The canvas fills the screen, or stopped (Escape, another window).
WEB_EXPORT(web_fullscreen)(int on)
{
    WebTold((WebEvent){ .kind = WEB_FULLSCREEN, .a = on });
}

WEB_EXPORT(web_focused)(int focused)
{
    WebTold((WebEvent){ .kind = WEB_FOCUSED, .a = focused });
}

// The names of the gamepads the page told of, each until its gamepad is heard of.
static char webGamepadNames[MAX_GAMEPADS][MAX_GAMEPAD_NAME_LENGTH] = { 0 };

// A gamepad is there, with a name and so many axes, or is gone. A browser shows a page a
// gamepad only once its user has pressed a button of it, so one that is plugged in is there
// from that press. The name is in memory web_alloc gave, and is freed here.
WEB_EXPORT(web_gamepad)(int gamepad, int connected, char *name, int axes)
{
    if ((gamepad >= 0) && (gamepad < MAX_GAMEPADS))
    {
        snprintf(webGamepadNames[gamepad], MAX_GAMEPAD_NAME_LENGTH, "%s", (name != NULL)? name : "");
        WebTold((WebEvent){ .kind = WEB_GAMEPAD, .a = gamepad, .b = connected, .c = axes });
    }

    RL_FREE(name);
}

// A button of raylib's (GAMEPAD_BUTTON_*) went down or came up.
WEB_EXPORT(web_gamepad_button)(int gamepad, int button, int down)
{
    WebTold((WebEvent){ .kind = WEB_GAMEPAD_BUTTON, .a = gamepad, .b = button, .c = down });
}

// An axis of raylib's (GAMEPAD_AXIS_*) is at value: a stick's from -1 to 1, a trigger's from
// -1, let go, to 1. An axis told of again before the module has polled is where it was last told.
WEB_EXPORT(web_gamepad_axis)(int gamepad, int axis, float value)
{
    for (int i = webEventCount - 1; i >= 0; i--)
    {
        WebEvent *told = &webEvents[i];

        if ((told->kind == WEB_GAMEPAD) && (told->a == gamepad)) break;
        if ((told->kind == WEB_GAMEPAD_AXIS) && (told->a == gamepad) && (told->b == axis))
        {
            told->x = value;
            return;
        }
    }

    WebTold((WebEvent){ .kind = WEB_GAMEPAD_AXIS, .a = gamepad, .b = axis, .x = value });
}

// A touch is told as its action and its points, which follow it in the queue: the queue keeps
// all of them or none. A move told after a move of as many points, with nothing between, is
// one move: its points are where they were last told.
static int webTouchAt = -1;         // The last touch told, while it and its points end the queue
static int webTouchInto = -1;       // Where its next point goes in the queue, or -1 where it has no room
static int webTouchLeft = 0;        // How many of its points are still to be told

// The touches of the canvas began, moved, ended or were cancelled (TOUCH_ACTION_*), and `count`
// points follow, each told by web_touch_point: every touch on the canvas, and those lifted.
WEB_EXPORT(web_touch)(int action, int count)
{
    if (count < 0) count = 0;
    webTouchLeft = count;

    if ((action == TOUCH_ACTION_MOVE) && (webTouchAt >= 0) && (webTouchAt + 1 + count == webEventCount) &&
        (webEvents[webTouchAt].kind == WEB_TOUCH) && (webEvents[webTouchAt].a == TOUCH_ACTION_MOVE) && (webEvents[webTouchAt].b == count))
    {
        webTouchInto = webTouchAt + 1;
    }
    else if (webEventCount + 1 + count <= WEB_MAX_EVENTS)
    {
        webTouchAt = webEventCount;
        WebTold((WebEvent){ .kind = WEB_TOUCH, .a = action, .b = count });
        webTouchInto = webEventCount;
    }
    else webTouchInto = -1;
}

// A point of the touch told last: its id, where it is on the canvas, and whether it was lifted.
WEB_EXPORT(web_touch_point)(int id, float x, float y, int lifted)
{
    if (webTouchLeft <= 0) return;
    webTouchLeft--;
    if (webTouchInto < 0) return;

    webEvents[webTouchInto] = (WebEvent){ .kind = WEB_TOUCH_POINT, .a = id, .b = lifted, .x = x, .y = y };
    webTouchInto++;
    if (webTouchInto > webEventCount) webEventCount = webTouchInto;
}

// The paths of the files of a drop, as they are told.
static char **webDropping = NULL;
static int webDroppingCount = 0;
static int webDroppingLeft = 0;

// Files were dropped on the canvas: `count` paths follow, each told by web_dropped once the page
// has put its file where the module opens it.
WEB_EXPORT(web_drop)(int count)
{
    for (int i = 0; i < webDroppingCount; i++) RL_FREE(webDropping[i]);
    RL_FREE(webDropping);
    webDropping = NULL;
    webDroppingCount = 0;
    webDroppingLeft = 0;

    if (count <= 0) return;

    webDropping = (char **)RL_CALLOC(count, sizeof(char *));
    webDroppingLeft = count;
}

// The path of a file of the drop told last, in memory web_alloc gave, which is freed here. The
// last one queues the drop, which the program sees when it next polls, as GLFW's is.
WEB_EXPORT(web_dropped)(char *path)
{
    if (webDroppingLeft > 0)
    {
        webDropping[webDroppingCount] = (char *)RL_CALLOC(MAX_FILEPATH_LENGTH, sizeof(char));
        strncpy(webDropping[webDroppingCount], (path != NULL)? path : "", MAX_FILEPATH_LENGTH - 1);
        webDroppingCount++;
        webDroppingLeft--;

        if (webDroppingLeft == 0)
        {
            if (webEventCount < WEB_MAX_EVENTS)
            {
                WebTold((WebEvent){ .kind = WEB_DROP, .a = webDroppingCount, .paths = webDropping });
                webDropping = NULL;
                webDroppingCount = 0;
            }
            else web_drop(0);
        }
    }

    RL_FREE(path);
}

// What each key is named under the keyboard's layout, as the page last read it.
#define WEB_KEY_NAME_SIZE 16
static char webKeyNames[MAX_KEYBOARD_KEYS][WEB_KEY_NAME_SIZE] = { 0 };

// The name of a key of raylib's (KEY_*) under the keyboard's layout, or NULL where the layout
// names it nothing. The page reads the layout as the program opens its window and whenever it
// may have changed. The name is in memory web_alloc gave, and is freed here.
WEB_EXPORT(web_key_name)(int key, char *name)
{
    if ((key > 0) && (key < MAX_KEYBOARD_KEYS)) snprintf(webKeyNames[key], WEB_KEY_NAME_SIZE, "%s", (name != NULL)? name : "");

    RL_FREE(name);
}

WEB_EXPORT(web_close)(void)
{
    CORE.Window.shouldClose = true;
}

#if SUPPORT_GESTURES_SYSTEM && SUPPORT_MOUSE_GESTURES
// The mouse is a touch to the gestures, as it is on a desktop: one point, where the pointer is.
static void WebMouseGesture(int action, Vector2 position)
{
    GestureEvent gesture = { 0 };
    gesture.touchAction = action;
    gesture.pointId[0] = 0;
    gesture.pointCount = 1;
    gesture.position[0].x = position.x/(float)GetScreenWidth();
    gesture.position[0].y = position.y/(float)GetScreenHeight();
    ProcessGestureEvent(gesture);
}
#endif

// A touch of `count` points, each in the screen's pixels, as raylib's own touch screens hear
// one (Android's): the gestures are told every point, the lifted among them, and the touches
// are those still on the canvas. The first of them is the mouse's place and holds its left
// button, so that a program written for a mouse is driven by a finger.
static void WebTouched(int action, const WebEvent *points, int count)
{
#if SUPPORT_GESTURES_SYSTEM
    GestureEvent gesture = { 0 };
    gesture.touchAction = action;
    for (int i = 0; (i < count) && (gesture.pointCount < MAX_TOUCH_POINTS); i++)
    {
        gesture.pointId[gesture.pointCount] = points[i].a;
        gesture.position[gesture.pointCount].x = points[i].x/(float)GetScreenWidth();
        gesture.position[gesture.pointCount].y = points[i].y/(float)GetScreenHeight();
        gesture.pointCount++;
    }
    ProcessGestureEvent(gesture);
#endif

    CORE.Input.Touch.pointCount = 0;
    for (int i = 0; (i < count) && (CORE.Input.Touch.pointCount < MAX_TOUCH_POINTS); i++)
    {
        if (points[i].b) continue;

        CORE.Input.Touch.pointId[CORE.Input.Touch.pointCount] = points[i].a;
        CORE.Input.Touch.position[CORE.Input.Touch.pointCount] = (Vector2){ points[i].x, points[i].y };
        CORE.Input.Touch.pointCount++;
    }

    CORE.Input.Touch.currentTouchState[MOUSE_BUTTON_LEFT] = (CORE.Input.Touch.pointCount > 0)? 1 : 0;

    // Where the last finger was lifted, the mouse stays. A touch that begins or ends moves it
    // there without moving it by as much.
    if ((CORE.Input.Touch.pointCount == 0) && (count == 0)) return;
    Vector2 first = (CORE.Input.Touch.pointCount > 0)? CORE.Input.Touch.position[0] : (Vector2){ points[0].x, points[0].y };
    if (action != TOUCH_ACTION_MOVE) CORE.Input.Mouse.previousPosition = first;
    CORE.Input.Mouse.currentPosition = first;
}

// Take in what the page told: the event, and for a touch the points that follow it, of the
// `left` events the queue has from it. Returns how many it took.
static int WebHeard(const WebEvent *event, int left)
{
    switch (event->kind)
    {
        case WEB_KEY:
        {
            int key = event->a;
            if ((key <= 0) || (key >= MAX_KEYBOARD_KEYS)) break;

            if (event->c) CORE.Input.Keyboard.keyRepeatInFrame[key] = 1;
            else CORE.Input.Keyboard.currentKeyState[key] = event->b? 1 : 0;

            // The exit key closes the window, as it does a desktop's.
            if ((key == CORE.Input.Keyboard.exitKey) && event->b) CORE.Window.shouldClose = true;

            if (event->b && !event->c && (CORE.Input.Keyboard.keyPressedQueueCount < MAX_KEY_PRESSED_QUEUE))
            {
                CORE.Input.Keyboard.keyPressedQueue[CORE.Input.Keyboard.keyPressedQueueCount] = key;
                CORE.Input.Keyboard.keyPressedQueueCount++;
            }
        } break;
        case WEB_CHAR:
        {
            if (CORE.Input.Keyboard.charPressedQueueCount < MAX_CHAR_PRESSED_QUEUE)
            {
                CORE.Input.Keyboard.charPressedQueue[CORE.Input.Keyboard.charPressedQueueCount] = event->a;
                CORE.Input.Keyboard.charPressedQueueCount++;
            }
        } break;
        case WEB_MOUSE_MOVE:
        {
            // A captured pointer has no place, so its moves are added up, as GLFW's
            // disabled cursor does.
            if (CORE.Input.Mouse.cursorLocked)
            {
                CORE.Input.Mouse.currentPosition.x += event->dx;
                CORE.Input.Mouse.currentPosition.y += event->dy;
            }
            else
            {
                CORE.Input.Mouse.currentPosition.x = event->x;
                CORE.Input.Mouse.currentPosition.y = event->y;
            }
            CORE.Input.Touch.position[0] = CORE.Input.Mouse.currentPosition;
#if SUPPORT_GESTURES_SYSTEM && SUPPORT_MOUSE_GESTURES
            WebMouseGesture(TOUCH_ACTION_MOVE, CORE.Input.Touch.position[0]);
#endif
        } break;
        case WEB_MOUSE_BUTTON:
        {
            if ((event->a < 0) || (event->a >= MAX_MOUSE_BUTTONS)) break;

            CORE.Input.Mouse.currentButtonState[event->a] = event->b? 1 : 0;
            CORE.Input.Touch.currentTouchState[event->a] = event->b? 1 : 0;
#if SUPPORT_GESTURES_SYSTEM && SUPPORT_MOUSE_GESTURES
            WebMouseGesture(event->b? TOUCH_ACTION_DOWN : TOUCH_ACTION_UP, GetMousePosition());
#endif
        } break;
        case WEB_MOUSE_WHEEL:
        {
            CORE.Input.Mouse.currentWheelMove.x += event->x;
            CORE.Input.Mouse.currentWheelMove.y += event->y;
        } break;
        case WEB_CURSOR_CAPTURED: CORE.Input.Mouse.cursorLocked = event->a? true : false; break;
        case WEB_FULLSCREEN:
        {
            if (event->a) FLAG_SET(CORE.Window.flags, FLAG_FULLSCREEN_MODE);
            else FLAG_CLEAR(CORE.Window.flags, FLAG_FULLSCREEN_MODE);
        } break;
        case WEB_FOCUSED:
        {
            if (event->a) FLAG_CLEAR(CORE.Window.flags, FLAG_WINDOW_UNFOCUSED);
            else FLAG_SET(CORE.Window.flags, FLAG_WINDOW_UNFOCUSED);
        } break;
        case WEB_GAMEPAD:
        {
            int gamepad = event->a;
            if ((gamepad < 0) || (gamepad >= MAX_GAMEPADS)) break;

            // A gamepad that came or went holds nothing down, and its triggers are let go.
            for (int i = 0; i < MAX_GAMEPAD_BUTTONS; i++) CORE.Input.Gamepad.currentButtonState[gamepad][i] = 0;
            for (int i = 0; i < MAX_GAMEPAD_AXES; i++) CORE.Input.Gamepad.axisState[gamepad][i] = 0.0f;
            CORE.Input.Gamepad.axisState[gamepad][GAMEPAD_AXIS_LEFT_TRIGGER] = -1.0f;
            CORE.Input.Gamepad.axisState[gamepad][GAMEPAD_AXIS_RIGHT_TRIGGER] = -1.0f;

            CORE.Input.Gamepad.ready[gamepad] = event->b? true : false;
            CORE.Input.Gamepad.axisCount[gamepad] = event->b? ((event->c < MAX_GAMEPAD_AXES)? event->c : MAX_GAMEPAD_AXES) : 0;
            snprintf(CORE.Input.Gamepad.name[gamepad], MAX_GAMEPAD_NAME_LENGTH, "%s", event->b? webGamepadNames[gamepad] : "");
        } break;
        case WEB_GAMEPAD_BUTTON:
        {
            if ((event->a < 0) || (event->a >= MAX_GAMEPADS) || (event->b <= 0) || (event->b >= MAX_GAMEPAD_BUTTONS)) break;

            CORE.Input.Gamepad.currentButtonState[event->a][event->b] = event->c? 1 : 0;
            if (event->c) CORE.Input.Gamepad.lastButtonPressed = event->b;
        } break;
        case WEB_GAMEPAD_AXIS:
        {
            if ((event->a < 0) || (event->a >= MAX_GAMEPADS) || (event->b < 0) || (event->b >= MAX_GAMEPAD_AXES)) break;

            CORE.Input.Gamepad.axisState[event->a][event->b] = event->x;
        } break;
        case WEB_TOUCH:
        {
            int points = 0;
            while ((points < event->b) && (1 + points < left) && (event[1 + points].kind == WEB_TOUCH_POINT)) points++;

            WebTouched(event->a, event + 1, points);
            return 1 + points;
        }
        case WEB_DROP:
        {
            // A drop replaces the one before, which the program did not unload, as GLFW's does.
            for (unsigned int i = 0; i < CORE.Window.dropFileCount; i++) RL_FREE(CORE.Window.dropFilepaths[i]);
            RL_FREE(CORE.Window.dropFilepaths);

            CORE.Window.dropFileCount = event->a;
            CORE.Window.dropFilepaths = event->paths;
        } break;
        default: break;
    }

    return 1;
}

// The canvas's pixels to one of the page's, as the window was last sized.
static float webScale = 1.0f;

// The window is as large as the page says, and its canvas as many pixels: the page's layout
// changed them, or the display's pixels did, or the program asked for another size. A window
// of high DPI is as a desktop's (GLFW's on macOS): its screen is in the page's pixels, which
// the pointer and the touches are in too, and it is drawn at the canvas's, the screen scaled
// up to them. Returns whether any of it changed.
static bool WebSized(void)
{
    int width = web_host_width();
    int height = web_host_height();
    int renderWidth = web_host_render_width();
    int renderHeight = web_host_render_height();
    float scale = web_host_scale();

    if ((width <= 0) || (height <= 0) || (renderWidth <= 0) || (renderHeight <= 0) || (scale <= 0.0f)) return false;
    if ((width == CORE.Window.screen.width) && (height == CORE.Window.screen.height) &&
        (renderWidth == CORE.Window.render.width) && (renderHeight == CORE.Window.render.height) && (scale == webScale)) return false;

    webScale = scale;
    CORE.Window.render.width = renderWidth;
    CORE.Window.render.height = renderHeight;
    CORE.Window.screen.width = width;
    CORE.Window.screen.height = height;
    CORE.Window.currentFbo.width = renderWidth;
    CORE.Window.currentFbo.height = renderHeight;
    CORE.Window.display.width = width;
    CORE.Window.display.height = height;
    CORE.Window.screenScale = FLAG_IS_SET(CORE.Window.flags, FLAG_WINDOW_HIGHDPI)? MatrixScale(scale, scale, 1.0f) : MatrixIdentity();

    return true;
}

// Room in the module's memory for what the page hands it (a string GL answers with).
__attribute__((export_name("web_alloc"))) void *web_alloc(int size)
{
    return RL_MALLOC(size);
}

//----------------------------------------------------------------------------------
// Module Internal Functions Declaration
//----------------------------------------------------------------------------------
int InitPlatform(void);          // Initialize platform (graphics, inputs and more)
void ClosePlatform(void);        // Close platform

//----------------------------------------------------------------------------------
// Module Functions Definition: Window and Graphics Device
//----------------------------------------------------------------------------------

bool WindowShouldClose(void)
{
    if (CORE.Window.ready) return CORE.Window.shouldClose;
    else return true;
}

// The page answers with web_fullscreen: a browser fills the screen only soon after its
// user's key or click, and leaves it on Escape.
void ToggleFullscreen(void)
{
    web_host_fullscreen(FLAG_IS_SET(CORE.Window.flags, FLAG_FULLSCREEN_MODE)? 0 : 1);
}

void ToggleBorderlessWindowed(void) { }
void MaximizeWindow(void) { }
void MinimizeWindow(void) { }
void RestoreWindow(void) { }
void SetWindowState(unsigned int flags) { FLAG_SET(CORE.Window.flags, flags); }
void ClearWindowState(unsigned int flags) { FLAG_CLEAR(CORE.Window.flags, flags); }
void SetWindowIcon(Image image) { }
void SetWindowIcons(Image *images, int count) { }
void SetWindowTitle(const char *title) { CORE.Window.title = title; web_host_title(title); }
void SetWindowPosition(int x, int y) { }
void SetWindowMonitor(int monitor) { }

void SetWindowMinSize(int width, int height)
{
    CORE.Window.screenMin.width = width;
    CORE.Window.screenMin.height = height;
}

void SetWindowMaxSize(int width, int height)
{
    CORE.Window.screenMax.width = width;
    CORE.Window.screenMax.height = height;
}

// A resizable window is the page's to size; any other is the size asked for, which
// PollInputEvents then finds the canvas to be.
void SetWindowSize(int width, int height)
{
    if ((width > 0) && (height > 0)) web_host_size(width, height);
}

void SetWindowOpacity(float opacity) { }
void SetWindowFocused(void) { }
void *GetWindowHandle(void) { return NULL; }
int GetMonitorCount(void) { return 1; }
int GetCurrentMonitor(void) { return 0; }
Vector2 GetMonitorPosition(int monitor) { return (Vector2){ 0, 0 }; }
int GetMonitorWidth(int monitor) { return CORE.Window.display.width; }
int GetMonitorHeight(int monitor) { return CORE.Window.display.height; }
int GetMonitorPhysicalWidth(int monitor) { return 0; }
int GetMonitorPhysicalHeight(int monitor) { return 0; }
int GetMonitorRefreshRate(int monitor) { return 60; }
const char *GetMonitorName(int monitor) { return "canvas"; }
Vector2 GetWindowPosition(void) { return (Vector2){ 0, 0 }; }

// The display's pixels to one of the page's for a window of high DPI, which follows the page as
// it is zoomed and moved between screens; 1 for any other, as a desktop's is.
Vector2 GetWindowScaleDPI(void) { return (Vector2){ webScale, webScale }; }

// The browser writes the clipboard only where it lets the page (a page that has the focus, in
// some soon after its user's key or click). Where it does not, the log says so, and the
// clipboard is as it was.
void SetClipboardText(const char *text)
{
    char *refused = web_host_clipboard_set((text != NULL)? text : "");

    if (refused != NULL)
    {
        TRACELOG(LOG_WARNING, "SYSTEM: The browser did not let the page write the clipboard: %s", refused);
        RL_FREE(refused);
    }
}

// The clipboard's text as last read, until it is read again.
static char *webClipboardText = NULL;

// The browser gives the page the clipboard's text where its user lets it, which it may ask
// them, and the program waits for the answer. Where it does not, the log says so, and the
// answer is a window's that finds no text there: NULL.
const char *GetClipboardText(void)
{
    int refused = 0;
    char *said = web_host_clipboard_text(&refused);

    RL_FREE(webClipboardText);
    webClipboardText = NULL;

    if (refused)
    {
        TRACELOG(LOG_WARNING, "SYSTEM: The browser did not give the page the clipboard's text: %s", (said != NULL)? said : "");
        RL_FREE(said);
        return NULL;
    }

    webClipboardText = said;
    return webClipboardText;
}

Image GetClipboardImage(void)
{
    Image image = { 0 };
    return image;
}

// The pointer over the canvas as the program last asked: hidden, or its shape.
static void WebCursorLook(void)
{
    web_host_cursor_look(CORE.Input.Mouse.cursorHidden? 0 : 1, CORE.Input.Mouse.cursor);
}

void ShowCursor(void)
{
    CORE.Input.Mouse.cursorHidden = false;
    WebCursorLook();
}

void HideCursor(void)
{
    CORE.Input.Mouse.cursorHidden = true;
    WebCursorLook();
}

// The page answers with web_cursor_captured: a browser grants the capture only on its
// user's click, and takes it back on Escape. A disabled pointer is hidden from then, as a
// desktop's is, and an enabled one shown in the shape the program last gave it.
void EnableCursor(void)
{
    web_host_cursor(0);
    CORE.Input.Mouse.cursorHidden = false;
    WebCursorLook();
}

void DisableCursor(void)
{
    web_host_cursor(1);
    CORE.Input.Mouse.cursorHidden = true;
    WebCursorLook();
}

// The page shows the canvas while the module is suspended, and wakes it for the next frame.
void SwapScreenBuffer(void)
{
    web_host_frame();
}

//----------------------------------------------------------------------------------
// Module Functions Definition: Misc
//----------------------------------------------------------------------------------

double GetTime(void)
{
    struct timespec ts = { 0 };
    clock_gettime(CLOCK_MONOTONIC, &ts);
    unsigned long long int nanoSeconds = (unsigned long long int)ts.tv_sec*1000000000LLU + (unsigned long long int)ts.tv_nsec;

    return (double)(nanoSeconds - CORE.Time.base)*1e-9;
}

// The URL opens in a tab or window of its own, where the browser opens one: soon after its
// user's key or click. The string is checked as raylib's desktop platforms check it, and a
// URL that is a script is refused, since it would run in the page rather than open.
void OpenURL(const char *url)
{
    if (strchr(url, '\'') != NULL) TRACELOG(LOG_WARNING, "SYSTEM: Provided URL could be potentially malicious, avoid [\'] character");
    else
    {
        int opened = web_host_open_url(url);

        if (opened == -2) TRACELOG(LOG_WARNING, "SYSTEM: Provided URL is no URL the page can open");
        else if (opened == -1) TRACELOG(LOG_WARNING, "SYSTEM: Provided URL is a script, which a page does not open");
        else if (opened == 0) TRACELOG(LOG_WARNING, "OpenURL() the browser opened no tab or window for it: it opens one only soon after its user's key or click");
    }
}

//----------------------------------------------------------------------------------
// Module Functions Definition: Inputs
//----------------------------------------------------------------------------------

// A browser maps a gamepad itself, to the standard layout, and takes no mappings.
int SetGamepadMappings(const char *mappings) { return 0; }

// The page shakes the gamepad where the browser and the gamepad can: its strong motor is the
// left one and its weak motor the right.
void SetGamepadVibration(int gamepad, float leftMotor, float rightMotor, float duration)
{
    if ((gamepad < 0) || (gamepad >= MAX_GAMEPADS) || !CORE.Input.Gamepad.ready[gamepad] || (duration <= 0.0f)) return;

    if (leftMotor < 0.0f) leftMotor = 0.0f;
    if (leftMotor > 1.0f) leftMotor = 1.0f;
    if (rightMotor < 0.0f) rightMotor = 0.0f;
    if (rightMotor > 1.0f) rightMotor = 1.0f;
    if (duration > MAX_GAMEPAD_VIBRATION_TIME) duration = MAX_GAMEPAD_VIBRATION_TIME;

    web_host_gamepad_vibration(gamepad, leftMotor, rightMotor, duration);
}

void SetMousePosition(int x, int y)
{
    CORE.Input.Mouse.currentPosition = (Vector2){ (float)x, (float)y };
    CORE.Input.Mouse.previousPosition = CORE.Input.Mouse.currentPosition;
}

// The pointer's shape over the canvas, as the browser draws it, whenever it is shown.
void SetMouseCursor(int cursor)
{
    CORE.Input.Mouse.cursor = cursor;
    WebCursorLook();
}

// What the key is named under the keyboard's layout, as the browser tells it: where it tells
// none (a browser with no keyboard map, a key that writes nothing), "".
const char *GetKeyName(int key)
{
    if ((key <= 0) || (key >= MAX_KEYBOARD_KEYS)) return "";

    return webKeyNames[key];
}

// Close the last frame's account, then take in what the page told since the last poll.
void PollInputEvents(void)
{
#if SUPPORT_GESTURES_SYSTEM
    UpdateGestures();
#endif

    CORE.Input.Keyboard.keyPressedQueueCount = 0;
    CORE.Input.Keyboard.charPressedQueueCount = 0;
    CORE.Input.Gamepad.lastButtonPressed = 0;

    for (int i = 0; i < MAX_KEYBOARD_KEYS; i++)
    {
        CORE.Input.Keyboard.previousKeyState[i] = CORE.Input.Keyboard.currentKeyState[i];
        CORE.Input.Keyboard.keyRepeatInFrame[i] = 0;
    }

    for (int i = 0; i < MAX_MOUSE_BUTTONS; i++) CORE.Input.Mouse.previousButtonState[i] = CORE.Input.Mouse.currentButtonState[i];

    for (int i = 0; i < MAX_GAMEPADS; i++)
    {
        for (int k = 0; k < MAX_GAMEPAD_BUTTONS; k++) CORE.Input.Gamepad.previousButtonState[i][k] = CORE.Input.Gamepad.currentButtonState[i][k];
    }

    CORE.Input.Mouse.previousWheelMove = CORE.Input.Mouse.currentWheelMove;
    CORE.Input.Mouse.currentWheelMove = (Vector2){ 0.0f, 0.0f };
    CORE.Input.Mouse.previousPosition = CORE.Input.Mouse.currentPosition;

    for (int i = 0; i < MAX_TOUCH_POINTS; i++) CORE.Input.Touch.previousTouchState[i] = CORE.Input.Touch.currentTouchState[i];

    CORE.Window.resizedLastFrame = false;
    if (WebSized())
    {
        SetupViewport(CORE.Window.render.width, CORE.Window.render.height);
        CORE.Window.resizedLastFrame = true;
    }

    for (int i = 0; i < webEventCount; ) i += WebHeard(&webEvents[i], webEventCount - i);
    webEventCount = 0;
    webTouchAt = -1;
}

//----------------------------------------------------------------------------------
// Module Internal Functions Definition
//----------------------------------------------------------------------------------

int InitPlatform(void)
{
    if (!web_host_open(CORE.Window.screen.width, CORE.Window.screen.height, FLAG_IS_SET(CORE.Window.flags, FLAG_WINDOW_RESIZABLE)? 1 : 0,
        FLAG_IS_SET(CORE.Window.flags, FLAG_WINDOW_HIGHDPI)? 1 : 0))
    {
        TRACELOG(LOG_FATAL, "PLATFORM: The page has no WebGL 2 context for its canvas");
        return -1;
    }

    // The window is the canvas as the page made it: the size asked for, or its own layout's.
    WebSized();
    CORE.Window.ready = true;
    web_host_title(CORE.Window.title);

    TRACELOG(LOG_INFO, "DISPLAY: Device initialized successfully %s", FLAG_IS_SET(CORE.Window.flags, FLAG_WINDOW_HIGHDPI)? "(HighDPI)" : "");
    TRACELOG(LOG_INFO, "    > Screen size:  %i x %i", CORE.Window.screen.width, CORE.Window.screen.height);
    TRACELOG(LOG_INFO, "    > Render size:  %i x %i", CORE.Window.render.width, CORE.Window.render.height);

    // Every OpenGL ES 3.0 call is an import of the module: there is nothing to look up.
    rlLoadExtensions(NULL);

    InitTimer();
    CORE.Storage.basePath = GetWorkingDirectory();

    TRACELOG(LOG_INFO, "PLATFORM: WEB (host page): Initialized successfully");

    return 0;
}

void ClosePlatform(void) { }

// EOF
