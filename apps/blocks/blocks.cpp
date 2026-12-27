#include <array>
#include <bitset>
#include <cmath>
#include <cstdlib>
#include "../syscall.h"

using namespace std;

// 大きさの単位はすべてピクセル
const int kNumBlocksX = 10, kNumBlocksY = 5;
const int kBlockWidth = 20, kBlockHeight = 10;
const int kBarWidth = 30, kBarHeight = 5, kBallRadius = 5;
// kGapWidth, kGapHeight: ブロックの左右と上の余白  kGapBar: ブロックとバーの間
// kBarFloat: バーの下の余白
const int kGapWidth = 30, kGapHeight = 30, kGapBar = 80, kBarFloat = 10;

const int kCanvasWidth = kNumBlocksX * kBlockWidth + 2 * kGapWidth;
const int kCanvasHeight = kGapHeight + kNumBlocksY * kBlockHeight
                          + kGapBar + kBarHeight + kBarFloat;
const int kBarY = kCanvasHeight - kBarFloat - kBarHeight;

const int kFrameRate = 60;                // 1 秒に描くコマ数
const int kBarSpeed = kCanvasWidth / 2;   // 1 秒に進むピクセル数
const int kBallSpeed = kBarSpeed;

// ブロックが残っているかを 1 ビットで表す。blocks[行][列] が 1 なら残っている
array<bitset<kNumBlocksX>, kNumBlocksY> blocks;

// 描く関数で足している 4 と 24 は、ウィンドウの枠とタイトルバーの分

void DrawBlocks(uint64_t layer_id) {
    for (int by = 0; by < kNumBlocksY; ++by) {
        const int y = 24 + kGapHeight + by * kBlockHeight;
        // 0xff を 0, 8, 16 ビットずらすと、青、緑、赤になる
        const uint32_t color = 0xff << (by % 3) * 8;

        for (int bx = 0; bx < kNumBlocksX; ++bx) {
            if (blocks[by][bx]) {
                const int x = 4 + kGapWidth + bx * kBlockWidth;
                // 行の色に列の色を混ぜて、隣と違う色にする
                const uint32_t c = color | (0xff << ((bx + by) % 3) * 8);
                SyscallWinFillRectangle(layer_id, x, y, kBlockWidth, kBlockHeight, c);
            }
        }
    }
}

void DrawBar(uint64_t layer_id, int bar_x) {
    SyscallWinFillRectangle(layer_id, 4 + bar_x, 24 + kBarY,
                            kBarWidth, kBarHeight, 0xffffff);
}

// x, y はボールの中心。暗い緑の四角の上に、明るい緑の小さい四角を重ねる
void DrawBall(uint64_t layer_id, int x, int y) {
    SyscallWinFillRectangle(layer_id,
                            4 + x - kBallRadius, 24 + y - kBallRadius,
                            2 * kBallRadius, 2 * kBallRadius, 0x007f00);
    SyscallWinFillRectangle(layer_id,
                            4 + x - kBallRadius/2, 24 + y - kBallRadius/2,
                            kBallRadius, kBallRadius, 0x00ff00);
}

// x を min 以上 max 以下に収める
template <class T>
T LimitRange(const T& x, const T& min, const T& max) {
    if (x < min) {
        return min;
    } else if (x > max) {
        return max;
    }
    return x;
}

extern "C" void main(int argc, char** argv) {
    auto [layer_id, err_openwin]
        = SyscallOpenWindow(kCanvasWidth + 8, kCanvasHeight + 28, 10, 10, "blocks");
    if (err_openwin) {
        exit(err_openwin);
    }

    for (int y = 0; y < kNumBlocksY; ++y) {
        blocks[y].set();   // すべてのビットを 1 にする（ブロックが全部ある）
    }

    // ボールの最初の位置
    const int kBallX = kCanvasWidth/2 - kBallRadius - 20;
    const int kBallY = kCanvasHeight - kBarFloat - kBarHeight - kBallRadius - 20;

    int bar_x = kCanvasWidth/2 - kBarWidth/2;   // バーの左端
    int ball_x = kBallX, ball_y = kBallY;       // ボールの中心。ball_y が負なら落ちた後
    int move_dir = 0;                           // バーの動き。-1: 左, 0: 停止, 1: 右
    // ボールの向き（度）。0 は「止まっている」を表す
    // 画面は下に行くほど y が大きいので、45 は右下、-45 は右上になる
    int ball_dir = 0;
    int ball_dx = 0, ball_dy = 0;               // ボールが 1 コマで動く量
    unsigned long prev_timeout = 0;             // 前回のタイマーの時刻

    // 1 周で 1 コマ進める：描く → 次のコマまで待つ → バーを動かす → ボールを動かす
    while (true) {
        // 黒で消してから全部描き直す。ちらつかないよう、画面に出すのは最後の 1 回だけ
        SyscallWinFillRectangle(layer_id | LAYER_NO_REDRAW,
                                4, 24, kCanvasWidth, kCanvasHeight, 0);
        DrawBlocks(layer_id | LAYER_NO_REDRAW);
        DrawBar(layer_id | LAYER_NO_REDRAW, bar_x);
        if (ball_y >= 0) {
            DrawBall(layer_id | LAYER_NO_REDRAW, ball_x, ball_y);
        }
        SyscallWinRedraw(layer_id);

        // 次のコマのタイマーを作る（cube の Sleep と同じ考え方）
        if (prev_timeout == 0) {
            const auto timeout = SyscallCreateTimer(TIMER_ONESHOT_REL, 1, 1000 / kFrameRate);
            prev_timeout = timeout.value;
        } else {
            prev_timeout += 1000 / kFrameRate;
            SyscallCreateTimer(TIMER_ONESHOT_ABS, 1, prev_timeout);
        }

        // タイマーが来るまでの間、キー入力を受け取る
        AppEvent events[1];
        while (true) {
            SyscallReadEvent(events, 1);
            if (events[0].type == AppEvent::kTimerTimeout) {
                break;      // 次のコマへ
            } else if (events[0].type == AppEvent::kQuit) {
                goto fin;   // break では内側のループしか抜けられないので goto を使う
            } else if (events[0].type == AppEvent::kKeyPush) {
                if (!events[0].arg.keypush.press) {
                    // キーを離したら止める。離したことが届くので「押している間だけ動く」ができる
                    move_dir = 0;
                } else {
                    const auto keycode = events[0].arg.keypush.keycode;
                    if (keycode == 79 /* 右矢印 */) {
                        move_dir = 1;
                    } else if (keycode == 80 /* 左矢印 */) {
                        move_dir = -1;
                    } else if (keycode == 44 /* スペース */) {
                        if (ball_dir == 0 && ball_y < 0) {
                            // 落ちた後なら、ボールを最初の位置に戻す
                            ball_x = kBallX;
                            ball_y = kBallY;
                        } else if (ball_dir == 0) {
                            // 止まっているなら、右下へ動かし始める
                            ball_dir = 45;
                        }
                    }
                }
            }
        }

        // バーを動かす。LimitRange で画面の外に出ないようにする
        bar_x += move_dir * kBarSpeed / kFrameRate;
        bar_x = LimitRange(bar_x, 0, kCanvasWidth - kBarWidth - 1);

        if (ball_dir == 0) {
            continue;   // ボールが止まっているので、ここから下は不要
        }

        // このまま進んだときの位置。実際に動かす前に、何かに当たるかを調べる
        const int next_x = ball_x + ball_dx, next_y = ball_y + ball_dy;

        // 跳ね返り方は 2 通り
        //   180 - ball_dir: 左右が逆になる（縦の面に当たったとき）
        //   -ball_dir     : 上下が逆になる（横の面に当たったとき）
        // ball_dx や ball_dy の符号も見るのは、離れていく途中でもう一度跳ね返らないようにするため
        if ((ball_dx < 0 && next_x < kBallRadius) ||
            (ball_dx > 0 && kCanvasWidth - kBallRadius <= next_x)) {   // 左右の壁
            ball_dir = 180 - ball_dir;
        }
        if (ball_dy < 0 && next_y < kBallRadius) {   // 天井
            ball_dir = -ball_dir;
        } else if (bar_x <= next_x && next_x < bar_x + kBarWidth &&
                   ball_dy > 0 && kBarY - kBallRadius <= next_y) {   // バー
            ball_dir = -ball_dir;
        } else if (ball_dy > 0 && kCanvasHeight - kBallRadius <= next_y) {   // 落下
            ball_dir = 0;
            ball_y = -1;   // 「落ちた」印。スペースキーで最初の位置に戻る
            continue;
        }

        // ブロックに当たったか。まず、ブロックが並ぶ範囲の中かを調べる
        // （範囲の外のまま下で割り算をすると、blocks の範囲外を読んでしまう）
        if (kGapWidth <= next_x && next_x < kCanvasWidth - kGapWidth &&
            kGapHeight <= next_y && next_y < kGapHeight + kNumBlocksY * kBlockHeight) {
            // 座標をブロックの大きさで割ると、何列目、何行目かが分かる
            const int index_x = (next_x - kGapWidth) / kBlockWidth;
            const int index_y = (next_y - kGapHeight) / kBlockHeight;

            if (blocks[index_y].test(index_x)) {
                blocks[index_y].reset(index_x);   // ビットを 0 にして、ブロックを消す

                const int block_left = kGapWidth + index_x * kBlockWidth;
                const int block_right = block_left + kBlockWidth;
                const int block_top = kGapHeight + index_y * kBlockHeight;
                const int block_bottom = block_top + kBlockHeight;
                // 今の位置と次の位置の間に、ブロックのどの辺があるかで跳ね返り方を決める
                if ((ball_x < block_left && block_left <= next_x) ||
                    (block_right < ball_x && next_x <= block_right)) {   // 左右の辺
                    ball_dir = 180 - ball_dir;
                }
                if ((ball_y < block_top && block_top <= next_y) ||
                    (block_bottom < ball_y && next_y <= block_bottom)) {   // 上下の辺
                    ball_dir = -ball_dir;
                }
            }
        }

        // 向きから 1 コマで動く量を計算して、ボールを動かす。180 で割るのは度をラジアンにするため
        ball_dx = round(kBallSpeed * cos(M_PI * ball_dir / 180) / kFrameRate);
        ball_dy = round(kBallSpeed * sin(M_PI * ball_dir / 180) / kFrameRate);
        ball_x += ball_dx;
        ball_y += ball_dy;
    }

fin:
    SyscallCloseWindow(layer_id);
    exit(0);
}
