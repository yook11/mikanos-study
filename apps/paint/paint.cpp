#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "../syscall.h"

static const int kWidth = 200, kHeight = 130;

bool IsInside(int x, int y) {
    return 4 <= x && x < 4 + kWidth && 24 <= y && y < 24 + kHeight;
}

extern "C" void main(int argc, char** argv) {
    auto [layer_id, err_openwin]
        = SyscallOpenWindow(kWidth + 8, kHeight + 28, 10, 10, "paint");
    if (err_openwin) {
        exit(err_openwin);
    }

    AppEvent events[1];
    bool press = false;
    while (true) {
        auto [ n, err ] = SyscallReadEvent(events, 1);
        if (err) {
            printf("ReadEvent failed: %s\n", strerror(err));
            break;
        }
        if (events[0].type == AppEvent::kQuit) {
            break;
        } else if (events[0].type == AppEvent::kMouseMove) {
            auto& move = events[0].arg.mouse_move;
            const auto prev_x = move.x - move.dx;
            const auto prev_y = move.y - move.dy;
            if (press && IsInside(prev_x, prev_y) && IsInside(move.x, move.y)) {
                SyscallWinDrawLine(layer_id, prev_x, prev_y, move.x, move.y, 0x000000);
            }
        } else if (events[0].type == AppEvent::kMouseButton) {
            auto& mouse_button = events[0].arg.mouse_button;
            if (mouse_button.button == 0) {
                press = mouse_button.press;
                if (IsInside(mouse_button.x, mouse_button.y)) {
                    SyscallWinFillRectangle(layer_id, mouse_button.x, mouse_button.y, 1, 1, 0x000000);
                }
            }
        } else {
            printf("unknown event: type = %d\n", events[0].type);
        }
    }

    SyscallCloseWindow(layer_id);
    exit(0);
}