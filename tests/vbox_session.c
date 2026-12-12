/* Optional Linux test frontend for a dedicated, already registered JiMing
 * test copy set to Interpreter. Requires Oracle VirtualBox 7.2 and its SDK.
 * This is host tooling only. Normal users launch JiMing.vbox in the manager.
 * No VM is registered or reconfigured here. Input and screenshots use the
 * regular VBoxManage controlvm commands from a second terminal.
 */
#include "VBoxCAPIGlue.h"
#include <stdio.h>

/* Initialize IPRT before the C bindings. We use the runtime from the same
 * VirtualBox installation as the SDK; this is not a portable SDK symbol. */
extern int RTR3InitExe(int argc, char ***argv, unsigned flags);

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        HRESULT status_ = (expr);                                                                  \
        if (FAILED(status_)) {                                                                     \
            fprintf(stderr, "%s: %#x\n", #expr, (unsigned)status_);                               \
            goto done;                                                                             \
        }                                                                                          \
    } while (0)

int main(int argc, char **argv) {
    IVirtualBoxClient *client = NULL;
    IVirtualBox *vbox = NULL;
    IMachine *machine = NULL;
    ISession *session = NULL;
    IConsole *console = NULL;
    IProgress *progress = NULL;
    BSTR name = NULL;
    ULONG engine = 0, state = 0, previous = 0;
    int locked = 0, result = 1;
    LONG rc = 0;
    if (argc != 2) {
        fprintf(stderr, "Usage: %s NAME-OF-REGISTERED-IEM-TEST-COPY\n", argv[0]);
        return 2;
    }
    setbuf(stdout, NULL);
    if (RTR3InitExe(argc, &argv, 0) < 0 || VBoxCGlueInit()) {
        fprintf(stderr, "Could not initialize VirtualBox runtime and C API\n");
        return 2;
    }
    printf("VirtualBox SDK %u\n", g_pVBoxFuncs->pfnGetVersion());
    CHECK(g_pVBoxFuncs->pfnClientInitialize(NULL, &client));
    if (!client)
        goto done;
    CHECK(IVirtualBoxClient_get_VirtualBox(client, &vbox));
    CHECK(IVirtualBoxClient_get_Session(client, &session));
    if (g_pVBoxFuncs->pfnUtf8ToUtf16(argv[1], &name) || !name)
        goto done;
    CHECK(IVirtualBox_FindMachine(vbox, name, &machine));
    CHECK(IMachine_get_VMExecutionEngine(machine, &engine));
    if (engine != VMExecutionEngine_Interpreter) {
        fprintf(stderr, "This example is for an Interpreter test copy only.\n");
        goto done;
    }
    CHECK(IMachine_LockMachine(machine, session, LockType_VM));
    locked = 1;
    CHECK(ISession_GetConsole(session, &console));
    if (!console)
        goto done;
    CHECK(IConsole_PowerUp(console, &progress));
    CHECK(IProgress_WaitForCompletion(progress, -1));
    CHECK(IProgress_get_ResultCode(progress, &rc));
    if (FAILED(rc)) {
        IVirtualBoxErrorInfo *error = NULL;
        BSTR text = NULL;
        char *msg = NULL;
        IProgress_GetErrorInfo(progress, &error);
        if (error) {
            IVirtualBoxErrorInfo_get_Text(error, &text);
            if (text)
                g_pVBoxFuncs->pfnUtf16ToUtf8(text, &msg);
            IVirtualBoxErrorInfo_Release(error);
        }
        fprintf(stderr, "Power up: %#x: %s\n", (unsigned)rc, msg ? msg : "see VBox.log");
        if (msg)
            g_pVBoxFuncs->pfnUtf8Free(msg);
        if (text)
            g_pVBoxFuncs->pfnComUnallocString(text);
        goto done;
    }
    IProgress_Release(progress);
    progress = NULL;
    puts("VirtualBox running; shut down through the guest when finished.");
    for (;;) {
        g_pVBoxFuncs->pfnProcessEventQueue(150);
        CHECK(IConsole_GetState(console, &state));
        if (state != previous)
            printf("Machine state %u\n", (unsigned)state);
        previous = state;
        /* In particular, do not unlock during Stopping, Saving, or Restoring. */
        if (state == MachineState_PoweredOff || state == MachineState_Saved) {
            result = 0;
            break;
        }
        if (state == MachineState_Aborted || state == MachineState_AbortedSaved)
            break;
    }
done:
    if (progress)
        IProgress_Release(progress);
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
