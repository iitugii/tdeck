#pragma once
#include <lvgl.h>

// Cortana voice assistant screen.
// Touch: hold the Talk button to speak, let go to send.
// Keyboard: type a question and press Enter; Enter on an empty line starts or stops talking.
void CortanaScreenCreate(lv_obj_t *parent);
