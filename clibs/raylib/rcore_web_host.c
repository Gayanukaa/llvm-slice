/**********************************************************************************************
*
*   rcore_web_host - raylib's platform for a page that hosts it as a WebAssembly module
*
*   The window is a canvas of the page and the graphics device its WebGL 2 context, which the
*   module reaches through the OpenGL ES 3.0 calls it imports. The page gives the module the
*   few things below (web_host_*), and tells it what its user does by calling what the module
*   exports (web_key, web_mouse_move, ...), which the module takes in when it next polls its
*   input.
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
extern int web_host_open(int width, int height, int resizable);   // Take the canvas and make its context: 1 when made.
                                                    // A resizable window is the canvas as the page lays it out;
                                                    // any other is width by height, which the page scales to fit
extern int web_host_width(void);                    // The canvas's width in pixels, as it is drawn
extern int web_host_height(void);
extern void web_host_size(int width, int height);   // Make the canvas width by height, where it is not the page's to size
extern void web_host_frame(void);                   // Show the frame; returns at the page's next one
extern void web_host_wait(double seconds);          // Returns when the time has passed
extern void web_host_fullscreen(int on);            // Ask for the canvas to fill the screen, or to leave it
extern void web_host_title(const char *title);
extern void web_host_cursor(int captured);          // Ask for the pointer to be captured, or let it go
extern void web_host_cursor_shown(int shown);

//----------------------------------------------------------------------------------
// What the page calls
//----------------------------------------------------------------------------------

// The page tells the module what its user did while the module is suspended, which is in
// the middle of a frame's end. What it tells is kept in the order told, and takes effect
// when the frame's input is polled, after the frame before has been closed: so a key that
// went down since the last poll is one pressed in the next frame, as a desktop's is.
typedef enum { WEB_KEY, WEB_CHAR, WEB_MOUSE_MOVE, WEB_MOUSE_BUTTON, WEB_MOUSE_WHEEL, WEB_CURSOR_CAPTURED, WEB_FULLSCREEN, WEB_FOCUSED } WebEventKind;

typedef struct WebEvent {
    WebEventKind kind;
    int a, b, c;            // A key, whether it is down and whether it repeats; a button and whether it is down; a codepoint; a state
    float x, y, dx, dy;     // The pointer's place and how far it moved; the wheel's turn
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

WEB_EXPORT(web_close)(void)
{
    CORE.Window.shouldClose = true;
}

static void WebHeard(const WebEvent *event)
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
        } break;
        case WEB_MOUSE_BUTTON:
        {
            if ((event->a < 0) || (event->a >= MAX_MOUSE_BUTTONS)) break;

            CORE.Input.Mouse.currentButtonState[event->a] = event->b? 1 : 0;
            CORE.Input.Touch.currentTouchState[event->a] = event->b? 1 : 0;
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
        default: break;
    }
}

// The canvas is width by height: the page's layout changed it, or the program did.
static void WebResized(int width, int height)
{
    if ((width <= 0) || (height <= 0)) return;
    if ((width == CORE.Window.screen.width) && (height == CORE.Window.screen.height)) return;

    SetupViewport(width, height);
    CORE.Window.screen.width = width;
    CORE.Window.screen.height = height;
    CORE.Window.render.width = width;
    CORE.Window.render.height = height;
    CORE.Window.currentFbo.width = width;
    CORE.Window.currentFbo.height = height;
    CORE.Window.display.width = width;
    CORE.Window.display.height = height;
    CORE.Window.resizedLastFrame = true;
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
Vector2 GetWindowScaleDPI(void) { return (Vector2){ 1.0f, 1.0f }; }
void SetClipboardText(const char *text) { }
const char *GetClipboardText(void) { return ""; }

Image GetClipboardImage(void)
{
    Image image = { 0 };
    return image;
}

void ShowCursor(void)
{
    web_host_cursor_shown(1);
    CORE.Input.Mouse.cursorHidden = false;
}

void HideCursor(void)
{
    web_host_cursor_shown(0);
    CORE.Input.Mouse.cursorHidden = true;
}

// The page answers with web_cursor_captured: a browser grants the capture only on its
// user's click, and takes it back on Escape.
void EnableCursor(void)
{
    web_host_cursor(0);
    CORE.Input.Mouse.cursorHidden = false;
}

void DisableCursor(void)
{
    web_host_cursor(1);
    CORE.Input.Mouse.cursorHidden = true;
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

void OpenURL(const char *url) { }

//----------------------------------------------------------------------------------
// Module Functions Definition: Inputs
//----------------------------------------------------------------------------------

int SetGamepadMappings(const char *mappings) { return 0; }
void SetGamepadVibration(int gamepad, float leftMotor, float rightMotor, float duration) { }

void SetMousePosition(int x, int y)
{
    CORE.Input.Mouse.currentPosition = (Vector2){ (float)x, (float)y };
    CORE.Input.Mouse.previousPosition = CORE.Input.Mouse.currentPosition;
}

void SetMouseCursor(int cursor) { }
const char *GetKeyName(int key) { return ""; }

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

    CORE.Input.Mouse.previousWheelMove = CORE.Input.Mouse.currentWheelMove;
    CORE.Input.Mouse.currentWheelMove = (Vector2){ 0.0f, 0.0f };
    CORE.Input.Mouse.previousPosition = CORE.Input.Mouse.currentPosition;

    for (int i = 0; i < MAX_TOUCH_POINTS; i++) CORE.Input.Touch.previousTouchState[i] = CORE.Input.Touch.currentTouchState[i];

    CORE.Window.resizedLastFrame = false;
    WebResized(web_host_width(), web_host_height());

    for (int i = 0; i < webEventCount; i++) WebHeard(&webEvents[i]);
    webEventCount = 0;
}

//----------------------------------------------------------------------------------
// Module Internal Functions Definition
//----------------------------------------------------------------------------------

int InitPlatform(void)
{
    if (!web_host_open(CORE.Window.screen.width, CORE.Window.screen.height, FLAG_IS_SET(CORE.Window.flags, FLAG_WINDOW_RESIZABLE)? 1 : 0))
    {
        TRACELOG(LOG_FATAL, "PLATFORM: The page has no WebGL 2 context for its canvas");
        return -1;
    }

    // The window is the canvas as the page made it: the size asked for, or its own layout's.
    CORE.Window.screen.width = web_host_width();
    CORE.Window.screen.height = web_host_height();
    CORE.Window.display.width = CORE.Window.screen.width;
    CORE.Window.display.height = CORE.Window.screen.height;
    CORE.Window.render.width = CORE.Window.screen.width;
    CORE.Window.render.height = CORE.Window.screen.height;
    CORE.Window.currentFbo.width = CORE.Window.render.width;
    CORE.Window.currentFbo.height = CORE.Window.render.height;
    CORE.Window.ready = true;
    web_host_title(CORE.Window.title);

    TRACELOG(LOG_INFO, "DISPLAY: Device initialized successfully");
    TRACELOG(LOG_INFO, "    > Screen size:  %i x %i", CORE.Window.screen.width, CORE.Window.screen.height);

    // Every OpenGL ES 3.0 call is an import of the module: there is nothing to look up.
    rlLoadExtensions(NULL);

    InitTimer();
    CORE.Storage.basePath = GetWorkingDirectory();

    TRACELOG(LOG_INFO, "PLATFORM: WEB (host page): Initialized successfully");

    return 0;
}

void ClosePlatform(void) { }

// EOF
