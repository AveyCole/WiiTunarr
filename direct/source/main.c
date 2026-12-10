#include "gfx.h"
#include "player.h"
#include "ui.h"

#include <gccore.h>
#include <wiiuse/wpad.h>
#include <ogc/pad.h>
#include <stdlib.h>

static AppState s_app;

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    gfx_init();
    WPAD_Init();
    PAD_Init();
    player_init();

    ui_init(&s_app);

    while (SYS_MainLoop() && !s_app.exit_requested) {
        ui_update_input(&s_app);
        ui_render(&s_app);
    }

    player_shutdown();
    return 0;
}
