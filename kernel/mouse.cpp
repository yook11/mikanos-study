#include "mouse.hpp"
#include "graphics.hpp"
#include "layer.hpp"
#include <memory>
#include <limits>
#include "usb/classdriver/mouse.hpp"
#include "layer.hpp"
#include "task.hpp"

namespace {
    const int kMouseCursorWidth = 15;
    const int kMouseCursorHeight = 24;
    const PixelColor kMouseTransparentColor{0, 0, 1};

    constexpr char mouse_cursor_shape[kMouseCursorHeight][kMouseCursorWidth + 1] = {
        "@              ",
        "@@             ",
        "@.@            ",
        "@..@           ",
        "@...@          ",
        "@....@         ",
        "@.....@        ",
        "@......@       ",
        "@.......@      ",
        "@........@     ",
        "@.........@    ",
        "@..........@   ",
        "@...........@  ",
        "@............@ ",
        "@......@@@@@@@@",
        "@......@       ",
        "@....@@.@      ",
        "@...@ @.@      ",
        "@..@   @.@     ",
        "@.@    @.@     ",
        "@@      @.@    ",
        "@       @.@    ",
        "         @.@   ",
        "         @@@   ",
    };

    void DrawMouseCursor(PixelWriter* pixel_writer, Vector2D<int> position) {
        for (int dy = 0; dy < kMouseCursorHeight; ++dy) {
            for (int dx = 0; dx < kMouseCursorWidth; ++dx) {
                if (mouse_cursor_shape[dy][dx] == '@') {
                    pixel_writer->Write(position + Vector2D<int>{dx, dy}, {0, 0, 0});
                } else if (mouse_cursor_shape[dy][dx] == '.') {
                    pixel_writer->Write(position + Vector2D<int>{dx, dy}, {255, 255, 255});
                } else {
                    pixel_writer->Write(position + Vector2D<int>{dx, dy}, kMouseTransparentColor);
                }
            }
        }
    }

    void SendMouseMessage(
        Vector2D<int> newpos, Vector2D<int> position_difference, uint8_t buttons, uint8_t previous_buttons) {
        const auto active_layer_id = active_layer->GetActive();
        if (!active_layer_id) {
            return;
        }
        const auto layer = layer_manager->FindLayer(active_layer_id);

        const auto task_it = layer_task_map->find(active_layer_id);
        if (task_it == layer_task_map->end()) {
            return;
        }
        const auto relative_position = newpos - layer->GetPosition();

        if (position_difference.x != 0 || position_difference.y != 0) {
            Message msg{Message::kMouseMove};
            msg.arg.mouse_move.x = relative_position.x;
            msg.arg.mouse_move.y = relative_position.y;
            msg.arg.mouse_move.dx = position_difference.x;
            msg.arg.mouse_move.dy = position_difference.y;
            msg.arg.mouse_move.buttons = buttons;
            task_manager->SendMessage(task_it->second, msg);
        }

        if (previous_buttons != buttons) {
            const auto diff = previous_buttons ^ buttons;
            for (int i = 0; i < 8; ++i) {
                if ((diff >> i) & 1) {
                    Message msg{Message::kMouseButton};
                    msg.arg.mouse_button.x = relative_position.x;
                    msg.arg.mouse_button.y = relative_position.y;
                    msg.arg.mouse_button.press = (buttons >> i) & 1;
                    msg.arg.mouse_button.button = i;
                    task_manager->SendMessage(task_it->second, msg);
                }
            }
        }
    }
}

Mouse::Mouse(unsigned int layer_id) : layer_id_{layer_id} {}

void Mouse::OnInterrupt(uint8_t buttons, int8_t displacement_x, int8_t displacement_y) {
  const auto oldpos = position_;
  auto newpos = position_ + Vector2D<int>{displacement_x, displacement_y};
  newpos = ElementMin(newpos, ScreenSize() + Vector2D<int>{-1, -1});
  position_ = ElementMax(newpos, {0, 0});

  const auto posdiff = position_ - oldpos;

  layer_manager->Move(layer_id_, position_);

  const bool previous_left_pressed = (previous_buttons_ & 0x01);
  const bool left_pressed = (buttons & 0x01);
  if (!previous_left_pressed && left_pressed) {
    auto layer = layer_manager->FindLayerByPosition(position_, layer_id_);
    if (layer && layer->IsDraggable()) {
      const auto y_layer = position_.y - layer->GetPosition().y;
        if (y_layer < ToplevelWindow::kTopLeftMargin.y) {
            drag_layer_id_ = layer->ID();
        }
      active_layer->Activate(layer->ID());
    } else {
      active_layer->Activate(0);
    }
  } else if (previous_left_pressed && left_pressed) {
    if (drag_layer_id_ > 0) {
      layer_manager->MoveRelative(drag_layer_id_, posdiff);
    }
  } else if (previous_left_pressed && !left_pressed) {
    drag_layer_id_ = 0;
  }

  if (drag_layer_id_ == 0) {
    SendMouseMessage(newpos, posdiff, buttons, previous_buttons_);
  }

  previous_buttons_ = buttons;
}

void Mouse::SetPosition(Vector2D<int> position) {
    position_ = position;
    layer_manager->Move(layer_id_, position_);
}

void InitializeMouse() {
    auto mouse_window = std::make_shared<Window>(
        kMouseCursorWidth, kMouseCursorHeight, screen_config.pixel_format);
    mouse_window->SetTransparentColor(kMouseTransparentColor);
    DrawMouseCursor(mouse_window->Writer(), {0, 0});

    auto mouse_layer_id = layer_manager->NewLayer()
        .SetWindow(mouse_window)
        .ID();
    
    active_layer->SetMouseLayer(mouse_layer_id);

    auto mouse = std::make_shared<Mouse>(mouse_layer_id);
    mouse->SetPosition({200, 200});
    layer_manager->UpDown(mouse->LayerID(), std::numeric_limits<int>::max());

    usb::HIDMouseDriver::default_observer = 
        [mouse](uint8_t buttons, int8_t displacement_x, int8_t displacement_y) {
            mouse->OnInterrupt(buttons, displacement_x, displacement_y);
    };
}
