#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <limits>
#include "../syscall.h"

using namespace std;

template <class T>
struct Vector3D {
    T x, y, z;
};

template <class T>
struct Vector2D {
    T x, y;
};

void DrawObj(uint64_t layer_id);
void DrawSurface(uint64_t layer_id, int sur);

// ms ミリ秒待つ。待っている間に終了の操作（Ctrl+Q）があれば true を返す
bool Sleep(unsigned long ms) {
    // 前回のタイマーの時刻。static なので、関数を抜けても値が残る
    static unsigned long prev_timeout = 0;
    if (prev_timeout == 0) {
        // 1 回目は「今から ms ミリ秒後」
        const auto timeout = SyscallCreateTimer(TIMER_ONESHOT_REL, 1, ms);
        prev_timeout = timeout.value;
    } else {
        // 2 回目以降は「前回の時刻から ms ミリ秒後」
        // 毎回「今から」にすると、描画にかかった時間だけ少しずつ遅れるため
        prev_timeout += ms;
        SyscallCreateTimer(TIMER_ONESHOT_ABS, 1, prev_timeout);
    }

    AppEvent events[1];
    while (true) {
        SyscallReadEvent(events, 1);
        if (events[0].type == AppEvent::kTimerTimeout) {
            return false;
        }
        if (events[0].type == AppEvent::kQuit) {
            return true;
        }
        // それ以外（マウスなど）は無視して待ち続ける
    }
}

const int kScale = 50, kMargin = 10;
const int kCanvasSize = 3 * kScale + kMargin;

// 立方体の 8 つの頂点
const array<Vector3D<int>, 8> kCube{{
    { 1,  1,  1}, { 1,  1, -1}, { 1, -1,  1}, { 1, -1, -1},
    {-1,  1,  1}, {-1,  1, -1}, {-1, -1,  1}, {-1, -1, -1}
}};

// 6 つの面。数字は kCube の何番目の頂点かを表す
const array<array<int, 4>, 6> kSurface{{
    {0,4,6,2}, {1,3,7,5}, {0,2,3,1}, {0,1,5,4}, {4,5,7,6}, {6,7,3,2}
}};

// 面ごとの色
const array<uint32_t, kSurface.size()> kColor{
    0xff0000, 0x00ff00, 0xffff00, 0x0000ff, 0xff00ff, 0x00ffff
};

array<Vector3D<double>, kCube.size()> vert;   // 回転後の頂点の座標
array<double, kSurface.size()> centerz4;      // 面の中心の Z 座標を 4 倍した値
array<Vector2D<int>, kCube.size()> scr;       // 画面に描くときの頂点の座標

extern "C" void main(int argc, char** argv) {
    auto [layer_id, err_openwin]
        = SyscallOpenWindow(kCanvasSize + 8, kCanvasSize + 28, 10, 10, "cube");
    if (err_openwin) {
        exit(err_openwin);
    }

    const double to_rad = 3.14159265358979323 / 0x8000;   // 0x8000 が 180 度
    int thx = 0, thy = 0, thz = 0;

    while (true) {
        // 角度を少し進める。65536 で 1 周なので、& 0xffff で 0 に戻る
        thx = (thx + 182) & 0xffff;
        thy = (thy + 273) & 0xffff;
        thz = (thz + 364) & 0xffff;
        const double xp = cos(thx * to_rad), xa = sin(thx * to_rad);
        const double yp = cos(thy * to_rad), ya = sin(thy * to_rad);
        const double zp = cos(thz * to_rad), za = sin(thz * to_rad);

        // 8 つの頂点を X, Y, Z 軸の順に回転させる
        for (int i = 0; i < kCube.size(); ++i) {
            const auto cv = kCube[i];
            const double zt = kScale*cv.z * xp + kScale*cv.y * xa;   // X 軸まわり
            const double yt = kScale*cv.y * xp - kScale*cv.z * xa;
            const double xt = kScale*cv.x * yp + zt * ya;            // Y 軸まわり
            vert[i].z       = zt * yp - kScale*cv.x * ya;
            vert[i].x       = xt * zp - yt * za;                     // Z 軸まわり
            vert[i].y       = yt * zp + xt * za;
        }

        // 面ごとに、4 つの頂点の z を足して奥行きを求める
        for (int sur = 0; sur < kSurface.size(); ++sur) {
            centerz4[sur] = 0;
            for (int i = 0; i < 4; ++i) {
                centerz4[sur] += vert[kSurface[sur][i]].z;
            }
        }

        // 黒で消してから描く。ちらつかないよう、画面に出すのは最後の 1 回だけ
        SyscallWinFillRectangle(layer_id | LAYER_NO_REDRAW, 4, 24, kCanvasSize, kCanvasSize, 0);
        DrawObj(layer_id | LAYER_NO_REDRAW);
        SyscallWinRedraw(layer_id);
        if (Sleep(50)) {
            break;
        }
    }

    SyscallCloseWindow(layer_id);
    exit(0);
}

// 立方体全体を描く
void DrawObj(uint64_t layer_id) {
    // 立体の座標を画面の座標に変える。奥（z が大きい）ほど t が小さくなり、縮んで見える
    for (int i = 0; i < kCube.size(); ++i) {
        const double t = 6*kScale / (vert[i].z + 8*kScale);
        scr[i].x = (vert[i].x * t) + kCanvasSize/2;
        scr[i].y = (vert[i].y * t) + kCanvasSize/2;
    }

    // 奥の面から順に描く。後から描いた手前の面が上に重なる
    while (true) {
        double* const zmax = max_element(centerz4.begin(), centerz4.end());
        if (*zmax == numeric_limits<double>::lowest()) {
            break;   // 最大値が「済み」の印なら、全部の面が終わっている
        }
        const int sur = zmax - centerz4.begin();
        centerz4[sur] = numeric_limits<double>::lowest();   // 「済み」の印。もう最大には選ばれない

        // 面の辺 2 本の向きから、面がこちらを向いているかを調べる
        const auto v0 = vert[kSurface[sur][0]], v1 = vert[kSurface[sur][1]], v2 = vert[kSurface[sur][2]];
        const auto e0x = v1.x - v0.x;   // 頂点 0 → 1
        const auto e0y = v1.y - v0.y;
        const auto e1x = v2.x - v1.x;   // 頂点 1 → 2
        const auto e1y = v2.y - v1.y;
        if (e0x * e1y <= e0y * e1x) {
            DrawSurface(layer_id, sur);
        }
    }
}

// sur 番目の面を、横線を並べて塗りつぶす
void DrawSurface(uint64_t layer_id, int sur) {
    const auto& surface = kSurface[sur];
    int ymin = kCanvasSize;   // 面の一番上の y
    int ymax = 0;             // 面の一番下の y
    int y2x_up[kCanvasSize];     // y が増える向きの辺の、各 y での x
    int y2x_down[kCanvasSize];   // y が減る向きの辺の、各 y での x

    // 4 本の辺について、各 y での x を求める
    for (int i = 0; i < surface.size(); ++i) {
        const auto p0 = scr[surface[(i + 3) % 4]];   // 1 つ前の頂点
        const auto p1 = scr[surface[i]];
        ymin = min(ymin, p1.y);
        ymax = max(ymax, p0.y);
        if (p0.y == p1.y) {
            continue;   // 水平な辺は傾きを計算できない（0 で割ることになる）
        }

        int* y2x;   // x を書き込む配列
        int x0, y0, y1, dx;
        if (p0.y < p1.y) {        // 増える向き
            y2x = y2x_up;
            x0 = p0.x; y0 = p0.y; y1 = p1.y; dx = p1.x - p0.x;
        } else {                 // 減る向き。p0 と p1 を入れ替えて考える
            y2x = y2x_down;
            x0 = p1.x; y0 = p1.y; y1 = p0.y; dx = p0.x - p1.x;
        }

        // 傾き m は、y が 1 増えたときに x がどれだけ動くか
        const double m = static_cast<double>(dx) / (y1 - y0);
        // floor と ceil は float 用などもあるので、double 用を選んでおく
        const auto roundish = dx >= 0 ? static_cast<double(*)(double)>(floor)
                                      : static_cast<double(*)(double)>(ceil);
        for (int y = y0; y <= y1; ++y) {
            y2x[y] = roundish(m * (y - y0) + x0);
        }
    }

    // 上から 1 行ずつ、左端から右端まで高さ 1 の長方形で塗る
    for (int y = ymin; y <= ymax; ++y) {
        const int left = min(y2x_up[y], y2x_down[y]);
        const int right = max(y2x_up[y], y2x_down[y]);
        // 4 と 24 は、ウィンドウの枠とタイトルバーの分
        SyscallWinFillRectangle(layer_id, 4 + left, 24 + y, right - left + 1, 1, kColor[sur]);
    }
}
