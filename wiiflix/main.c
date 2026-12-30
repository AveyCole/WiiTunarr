#include "gfx.h"
#include "player.h"
#include "ui.h"

#include <gccore.h>
#include <wiiuse/wpad.h>
#include <ogc/pad.h>
#include <stdlib.h>

extern void library_finish(void);
static AppState s_app;

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    gfx_init();
    WPAD_Init();
    WPAD_SetDataFormat(WPAD_CHAN_0,WPAD_FMT_BTNS_ACC_IR);
    WPAD_SetVRes(WPAD_CHAN_0,640,480);
    PAD_Init();
    player_init();

    ui_init(&s_app);

    while (SYS_MainLoop() && !s_app.exit_requested) {
        ui_update_input(&s_app);
        ui_render(&s_app);
    }

    ui_finish_refresh();
    library_finish();
    player_shutdown();
    return 0;
}
