#pragma once

/* Small, version-independent desktop -> WebKit UI control protocol. */
struct sail_msg {
    int op, value;
    char text[2032];
};

enum {
    SAIL_GO = 1,
    SAIL_BACK,
    SAIL_FORWARD,
    SAIL_REFRESH,
    SAIL_STOP,
    SAIL_HOME,
    SAIL_ZOOM,
    SAIL_MUTE,
    SAIL_EXIT,
    SAIL_FIND,
    SAIL_INSERT,
    SAIL_TITLE = 100,
    SAIL_ADDRESS,
    SAIL_PROGRESS,
    SAIL_ERROR,
    SAIL_SOUND,
    SAIL_CAPS,
    SAIL_FULL,
    SAIL_SAVED,
    SAIL_APP,
    SAIL_DOWNLOAD_FAILED,
    SAIL_TLS
};

#define START_PAGE "file:///apps/start/index.html"
#define CINEMA "file:///apps/cinema/index.html"
#define WHITEBOARD "file:///apps/ink/index.html"
