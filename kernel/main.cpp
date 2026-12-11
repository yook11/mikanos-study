#include <cstdint>
#include <cstddef>
#include <cstdio>
#include <new>
#include <deque>
#include <memory>
#include <limits>

#include "frame_buffer_config.hpp"
#include "graphics.hpp"
#include "console.hpp"
#include "pci.hpp"
#include "logger.hpp"
#include "mouse.hpp"
#include "interrupt.hpp"
#include "asmfunc.h"
#include "memory_map.hpp"
#include "usb/xhci/xhci.hpp"
#include "paging.hpp"
#include "segment.hpp"
#include "memory_manager.hpp"
#include "layer.hpp"
#include "font.hpp"
#include "message.hpp"

void operator delete(void* obj) noexcept {
}

int printk(const char* format, ...) {
  va_list ap;
  int result;
  char s[1024];

  va_start(ap, format);
  result = vsprintf(s, format, ap);
  va_end(ap);

  return result;
}

// main ループでカウンタを描き直すので、関数の外に置いておく
std::shared_ptr<Window> main_window;
unsigned int main_window_layer_id;

void InitializeMainWindow() {
  main_window = std::make_shared<Window>(
    160, 52, screen_config.pixel_format);
  DrawWindow(*main_window->Writer(), "Hello Window");

  main_window_layer_id = layer_manager->NewLayer()
    .SetWindow(main_window)
    .SetDraggable(true)
    .Move({300, 100})
    .ID();

  layer_manager->UpDown(main_window_layer_id, std::numeric_limits<int>::max());
}

alignas(16) uint8_t kernel_main_stack[1024 * 1024];

extern "C" void KernelMainNewStack(
    const FrameBufferConfig& frame_buffer_config_ref,
    const MemoryMap& memory_map_ref) {
  MemoryMap memory_map(memory_map_ref);

  // 1 レイヤーができるまで画面に直接
  InitializeGraphics(frame_buffer_config_ref);
  InitializeConsole();
  printk("Welcome to MikanOS!\n");
  SetLogLevel(kWarn);

  InitializeSegmentation();
  InitializePaging();
  InitializeMemoryManager(memory_map);
  auto main_queue = new std::deque<Message>(32);
  InitializeInterrupt(main_queue);

  // 2 背景・コンソール・レイヤーマネージャーを用意する
  InitializeLayer();

  // 3 Hello Window を作ってレイヤーに登録する
  InitializeMainWindow();

  // 4 マウスカーソルを最前面に置き、全体を描く
  InitializeMouse();
  layer_manager->Draw({{0, 0}, ScreenSize()});

  printk("memory_map: %p\n", &memory_map);
  for (uintptr_t iter = reinterpret_cast<uintptr_t>(memory_map.buffer);
       iter < reinterpret_cast<uintptr_t>(memory_map.buffer) + memory_map.map_size;
       iter += memory_map.descripter_size) {
    auto desc = reinterpret_cast<MemoryDescriptor*>(iter);
    if (IsAvailable(static_cast<MemoryType>(desc->type))) {
      printk("type = %u, phys = %08lx - %08lx, pages = %lu, attr = %08lx\n",
          desc->type,
          desc->physical_start,
          desc->physical_start + desc->number_of_pages * 4096 - 1,
          desc->number_of_pages,
          desc->attribute);
    }
  }

  // 5 割り込みとキューを用意してから xHC を動かす
  InitializePCI();
  usb::xhci::Initialize();

  char str[128];
  unsigned int count = 0;

  while (true) {
    ++count;
    sprintf(str, "%010u", count);
    FillRectangle(*main_window->Writer(), {24, 28}, {8 * 10, 16}, {0xc6, 0xc6, 0xc6});
    WriteString(*main_window->Writer(), {24, 28}, str, {0, 0, 0});
    layer_manager->Draw(main_window_layer_id);

    __asm__("cli");
    if (main_queue->empty()) {
      __asm__("sti");
      continue;
    }

    Message msg = main_queue->front();
    main_queue->pop_front();
    __asm__("sti");

    switch (msg.type) {
      case Message::kInterruptXHCI:
        usb::xhci::ProcessEvents();
        break;
      default:
        Log(kError, "Unknown message type: %d\n", msg.type);
    }
  }
}

extern "C" void __cxa_pure_virtual() {
  while (1) __asm__("hlt");
}
