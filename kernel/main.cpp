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
#include "timer.hpp"
#include "acpi.hpp"
#include "keyboard.hpp"

void operator delete(void* obj) noexcept {
}

int printk(const char* format, ...) {
  va_list ap;
  int result;
  char s[1024];

  va_start(ap, format);
  result = vsprintf(s, format, ap);
  va_end(ap);

  console->PutString(s);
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
    const MemoryMap& memory_map_ref,
    const acpi::RSDP& acpi_table) {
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

  // 5 LAPIC タイマーを周期モードで動かし、割り込みを起こし始める
  acpi::Initialize(acpi_table);
  InitializeLAPICTimer(*main_queue);

  timer_manager->AddTimer(Timer(200, 2));
  timer_manager->AddTimer(Timer(600, -1));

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

  // 6 割り込みとキューを用意してから xHC を動かす
  InitializePCI();
  usb::xhci::Initialize();

  InitializeKeyboard(*main_queue);

  char str[128];

  while (true) {
    __asm__("cli");
    const auto tick = timer_manager->CurrentTick();
    __asm__("sti");

    sprintf(str, "%010lu", tick);
    FillRectangle(*main_window->Writer(), {24, 28}, {8 * 10, 16}, {0xc6, 0xc6, 0xc6});
    WriteString(*main_window->Writer(), {24, 28}, str, {0, 0, 0});
    layer_manager->Draw(main_window_layer_id);

    __asm__("cli");
    if (main_queue->empty()) {
      __asm__("sti\n\thlt");
      continue;
    }

    Message msg = main_queue->front();
    main_queue->pop_front();
    __asm__("sti");

    switch (msg.type) {
      case Message::kInterruptXHCI:
        usb::xhci::ProcessEvents();
        break;
      case Message::kInterruptLAPICTimer:
        printk("Timer interrupt\n");
        break;
      case Message::kTimerTimeout:
        printk("Timer: timeout = %lu, value = %d\n",
          msg.arg.timer.timeout, msg.arg.timer.value);
        if (msg.arg.timer.value > 0) {
          timer_manager->AddTimer(Timer(
            msg.arg.timer.timeout + 100, msg.arg.timer.value + 1
          ));
        }
        break;
      case Message::kKeyPush:
        if (msg.arg.keyboard.ascii != 0) {
          printk("%c", msg.arg.keyboard.ascii);
        }
        break;
      default:
        Log(kError, "Unknown message type: %d\n", msg.type);
    }
  }
}

extern "C" void __cxa_pure_virtual() {
  while (1) __asm__("hlt");
}
