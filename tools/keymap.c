/* Generate a portable xkb wire keymap on the build machine, not at boot. */
#include <xkbcommon/xkbcommon.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    struct xkb_context *ctx = xkb_context_new(0);
    struct xkb_keymap *k = xkb_keymap_new_from_names(ctx, &(struct xkb_rule_names){.layout = "us"}, 0);
    if (!k)
        return 1;
    char *s = xkb_keymap_get_as_string(k, XKB_KEYMAP_FORMAT_TEXT_V1);
    fwrite(s, 1, strlen(s) + 1, stdout);
    return 0;
}
