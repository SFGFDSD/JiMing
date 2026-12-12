/* Optional companion to vbox_session.c, for one already running IEM test copy.
 * Only sends a relative pointer movement OR one left click to the named guest.
 * It never clicks at the end of a move: inspect a screenshot before clicking.
 */
#include "VBoxCAPIGlue.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern int RTR3InitExe(int argc, char ***argv, unsigned flags);

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        HRESULT status_ = (expr);                                                                  \
        if (FAILED(status_)) {                                                                     \
            fprintf(stderr, "%s: %#x\n", #expr, (unsigned)status_);                               \
            goto done;                                                                             \
        }                                                                                          \
    } while (0)

static int delta(const char *text, int *n) {
    char *end;
    errno = 0;
    long value = strtol(text, &end, 10);
    if (errno || end == text || *end || value < -2048 || value > 2048)
        return 0;
    *n = (int)value;
    return 1;
}

static int chunk(int n) {
    return n > 62 ? 62 : (n < -62 ? -62 : n);
}

int main(int argc, char **argv) {
    IVirtualBoxClient *client = NULL;
    IVirtualBox *vbox = NULL;
    IMachine *machine = NULL;
    ISession *session = NULL;
    IConsole *console = NULL;
    IMouse *mouse = NULL;
    BSTR name = NULL;
    ULONG engine = 0, state = 0;
    int dx = 0, dy = 0, locked = 0, result = 1, pressed = 0;
    int click = argc == 3 && !strcmp(argv[2], "click");
    if (!click && !(argc == 5 && !strcmp(argv[2], "move") && delta(argv[3], &dx) &&
                    delta(argv[4], &dy))) {
        fprintf(stderr, "Usage: %s IEM-TEST-COPY {move DX DY | click}\n", argv[0]);
        return 2;
    }
    if (RTR3InitExe(argc, &argv, 0) < 0 || VBoxCGlueInit()) {
        fprintf(stderr, "Could not initialize VirtualBox runtime and C API\n");
        return 2;
    }
    CHECK(g_pVBoxFuncs->pfnClientInitialize(NULL, &client));
    if (!client)
        goto done;
    CHECK(IVirtualBoxClient_get_VirtualBox(client, &vbox));
    CHECK(IVirtualBoxClient_get_Session(client, &session));
    if (g_pVBoxFuncs->pfnUtf8ToUtf16(argv[1], &name) || !name)
        goto done;
    CHECK(IVirtualBox_FindMachine(vbox, name, &machine));
    CHECK(IMachine_get_VMExecutionEngine(machine, &engine));
    CHECK(IMachine_get_State(machine, &state));
    if (engine != VMExecutionEngine_Interpreter || state != MachineState_Running) {
        fprintf(stderr, "Expected an already running Interpreter test copy.\n");
        goto done;
    }
    CHECK(IMachine_LockMachine(machine, session, LockType_Shared));
    locked = 1;
    CHECK(ISession_GetConsole(session, &console));
    if (!console)
        goto done;
    CHECK(IConsole_get_Mouse(console, &mouse));
    if (!mouse)
        goto done;
    if (click) {
        CHECK(IMouse_PutMouseEvent(mouse, 0, 0, 0, 0, 1));
        pressed = 1;
        usleep(380000);
        CHECK(IMouse_PutMouseEvent(mouse, 0, 0, 0, 0, 0));
        pressed = 0;
    } else {
        while (dx || dy) {
            int x = chunk(dx), y = chunk(dy);
            CHECK(IMouse_PutMouseEvent(mouse, x, y, 0, 0, 0));
            dx -= x;
            dy -= y;
            usleep(175000);
        }
    }
    result = 0;
done:
    if (mouse) {
        if (pressed)
            IMouse_PutMouseEvent(mouse, 0, 0, 0, 0, 0);
        IMouse_Release(mouse);
    }
    if (console)
        IConsole_Release(console);
    if (locked)
        ISession_UnlockMachine(session);
    if (machine)
        IMachine_Release(machine);
    if (name)
        g_pVBoxFuncs->pfnUtf16Free(name);
    if (session)
        ISession_Release(session);
    if (vbox)
        IVirtualBox_Release(vbox);
    if (client) {
        IVirtualBoxClient_Release(client);
        g_pVBoxFuncs->pfnClientUninitialize();
    }
    VBoxCGlueTerm();
    return result;
}
