#include "terminal.hpp"

#include <vector>

#include "layer.hpp"
#include "task.hpp"
#include "window.hpp"
#include "logger.hpp"
#include "graphics.hpp"
#include "font.hpp"
#include "pci.hpp"
#include "fat.hpp"
#include "elf.hpp"
#include "paging.hpp"
#include "error.hpp"
#include "memory_manager.hpp"
#include "asmfunc.h"
#include "timer.hpp"
#include "error.hpp"
#include "task.hpp"
#include "keyboard.hpp"
#include "paging.hpp"
#include "font.hpp"

namespace {

constexpr Vector2D<int> kTerminalInitialPos{100, 200};
constexpr Vector2D<int> kTerminalCursorSize{7, 15};

WithError<int> MakeArgVector(char* command, char* first_arg,
        char** argv, int argv_len, char* argbuf, int argbuf_len) {
    int argc = 0;
    int argbuf_index = 0;

    auto push_to_argv = [&](const char* s) {
        if (argc >= argv_len || argbuf_index >= argbuf_len) {
            return MAKE_ERROR(Error::kFull);
        }

        argv[argc] = &argbuf[argbuf_index];
        ++argc;
        strcpy(&argbuf[argbuf_index], s);
        argbuf_index += strlen(s) + 1;
        return MAKE_ERROR(Error::kSuccess);
    };

    if (auto err = push_to_argv(command)) {
        return { argc, err };
    }
    if (!first_arg) {
        return { argc, MAKE_ERROR(Error::kSuccess) };
    }
    char* p = first_arg;
    while (true) {
        while (isspace(p[0])) {
            ++p;
        }
        if (p[0] == 0) {
            break;
        }

        const char* arg = p;
        while(p[0] != 0 && !isspace(p[0])) {
            ++p;
        }

        const bool is_end = p[0] == 0;
        p[0] = 0;
        if (auto err = push_to_argv(arg)) {
            return { argc, err };
        }
        if (is_end) {
            break;
        }
        ++p;
    }

    return { argc, MAKE_ERROR(Error::kSuccess) };
}

// ELF ヘッダの情報から、プログラムヘッダ表の先頭を指すポインタを返す
Elf64_Phdr* GetProgramHeader(Elf64_Ehdr* ehdr) {
    return reinterpret_cast<Elf64_Phdr*>(
        reinterpret_cast<uintptr_t>(ehdr) + ehdr->e_phoff);
}

// 最初の LOAD セグメントを配置する仮想アドレスを返す
uintptr_t GetFirstLoadAddress(Elf64_Ehdr* ehdr) {
    auto phdr = GetProgramHeader(ehdr);
    for (int i = 0; i < ehdr->e_phnum; ++i) {
        if (phdr[i].p_type != PT_LOAD) {
            continue;
        }
        return phdr[i].p_vaddr;
    }
    return 0;
}

WithError<uint64_t> CopyLoadSegments(Elf64_Ehdr* ehdr) {
    auto phdr = GetProgramHeader(ehdr);
    uint64_t last_addr = 0;
    for (int i = 0; i < ehdr->e_phnum; ++i) {
        if (phdr[i].p_type != PT_LOAD) {
            continue;
        }

        LinearAddress4Level dest_addr;
        dest_addr.value = phdr[i].p_vaddr;
        last_addr = std::max(last_addr, phdr[i].p_vaddr + phdr[i].p_memsz);
        // セグメントがページの途中から始まるときは、その分も含めてページ数を数える
        const auto num_4kpages =
            (dest_addr.parts.offset + phdr[i].p_memsz + 4095) / 4096;

        if (auto err = SetupPageMaps(dest_addr, num_4kpages, false)) {
            return { 0, err };
        }

        const auto src = reinterpret_cast<uint8_t*>(ehdr) + phdr[i].p_offset;
        const auto dst = reinterpret_cast<uint8_t*>(phdr[i].p_vaddr);
        memcpy(dst, src, phdr[i].p_filesz);
        memset(dst + phdr[i].p_filesz, 0, phdr[i].p_memsz - phdr[i].p_filesz);
    }
    return { last_addr, MAKE_ERROR(Error::kSuccess) };
}

WithError<uint64_t> LoadELF(Elf64_Ehdr* ehdr) {
    if (ehdr->e_type != ET_EXEC) {
        return { 0, MAKE_ERROR(Error::kInvalidFormat) };
    }

    const auto addr_first = GetFirstLoadAddress(ehdr);
    if (addr_first < 0xffff'8000'0000'0000) {
        return { 0, MAKE_ERROR(Error::kInvalidFormat) };
    }

    return CopyLoadSegments(ehdr);
}

WithError<PageMapEntry*> SetupPML4(Task& current_task) {
    auto pml4 = NewPageMap();
    if (pml4.error) {
        return pml4;
    }

    const auto current_pml4 = reinterpret_cast<PageMapEntry*>(GetCR3());
    memcpy(pml4.value, current_pml4, 256 * sizeof(uint64_t));

    const auto cr3 = reinterpret_cast<uint64_t>(pml4.value);
    SetCR3(cr3);
    current_task.Context().cr3 = cr3;
    return pml4;
}

Error FreePML4(Task& current_task) {
    const auto cr3 = current_task.Context().cr3;
    current_task.Context().cr3 = 0;
    ResetCR3();

    const FrameID frame{cr3 / kBytesPerFrame};
    return memory_manager->Free(frame, 1);
}

void ListAllEntries(Terminal* term, uint32_t dir_cluster) {
    while (dir_cluster != fat::kEndOfClusterchain) {
        auto dir = fat::GetSectorByCluster<fat::DirectoryEntry>(dir_cluster);
        for (int i = 0; i < fat::bytes_per_cluster / sizeof(fat::DirectoryEntry); ++i) {
            if (dir[i].name[0] == 0x00) {
                return;
            } else if (static_cast<uint8_t>(dir[i].name[0]) == 0xe5) {
                continue;
            } else if (dir[i].attr == fat::Attribute::kLongName) {
                continue;
            } else {
                char name[13];
                fat::FormatName(dir[i], name);
                term->Print(name);
                term->Print("\n");
            }
        }

        dir_cluster = fat::NextCluster(dir_cluster);
    }
}

} // namespace

std::map<fat::DirectoryEntry*, AppLoadInfo>* app_loads;

void Terminal::Print(char32_t c) {
    if (!show_window_) {
        return;
    }

    auto newline = [this]() {
        cursor_.x = 0;
        if (cursor_.y < kRows - 1) {
            ++cursor_.y;
        } else {
            Scroll();
        }
    };

    if (c == U'\n') {
        newline();
    } else if (IsHankaku(c)) {
        if (cursor_.x == kCoulumns) {
            newline();
        }
        WriteUnicode(*window_->Writer(), CalcCursorPos(), c, {255, 255, 255});
        ++cursor_.x;
    } else {
        if (cursor_.x >= kCoulumns - 1) {
            newline();
        }
        WriteUnicode(*window_->Writer(), CalcCursorPos(), c, {255, 255, 255});
        cursor_.x += 2;
    }
}

void Terminal::Print(const char* s, std::optional<size_t> len) {
    DrawCursor(false);

    // UTF-8 の文字列を 1 文字ずつ取り出して表示する
    const size_t num_bytes = len ? *len : strlen(s);
    size_t i = 0;
    while (i < num_bytes) {
        const size_t u8_size = CountUTF8Size(s[i]);
        // 不正なバイトや途中で切れた文字は、1 バイトだけ進めて読み飛ばす
        if (u8_size == 0 || num_bytes - i < u8_size) {
            Print(U'□');
            ++i;
            continue;
        }
        const auto [ u32, bytes ] = ConvertUTF8To32(&s[i]);
        Print(u32);
        i += bytes;
    }

    DrawCursor(true);

    if (show_window_) {
        // スクロールすると全部の行が動くので、内側全体を描き直す
        const Rectangle<int> draw_area{
            ToplevelWindow::kTopLeftMargin, window_->InnerSize()
        };
        Message msg = MakeLayerMessage(
            task_id_, LayerID(), LayerOperation::DrawArea, draw_area);
        __asm__("cli");
        task_manager->SendMessage(1, msg);
        __asm__("sti");
    }
}

Terminal::Terminal(uint64_t task_id, bool show_window) 
    : task_id_{task_id}, show_window_{show_window} {
    if (show_window_) {
        window_ = std::make_shared<ToplevelWindow>(
            kCoulumns * 8 + 8 + ToplevelWindow::kMarginX,
            kRows * 16 + 8 + ToplevelWindow::kMarginY,
            screen_config.pixel_format,
            "MikanTerm"
        );

        DrawTerminal(*window_->InnerWriter(), {0, 0}, window_->InnerSize());
        
        layer_id_ = layer_manager->NewLayer()
            .SetWindow(window_)
            .SetDraggable(true)
            .ID();
        
        Print(">");
    }
    cmd_history_.resize(8);
}

Rectangle<int> Terminal::BlinkCursor() {
    cursor_visible_ = !cursor_visible_;
    DrawCursor(cursor_visible_);

    return {CalcCursorPos(), kTerminalCursorSize};
}

void Terminal::DrawCursor(bool visible) {
    if (show_window_) {
        const auto color = visible? ToColor(0xffffff) : ToColor(0);
        FillRectangle(*window_->Writer(), CalcCursorPos(), kTerminalCursorSize, color);
    }
}

Vector2D<int> Terminal::CalcCursorPos() const {
    return ToplevelWindow::kTopLeftMargin + 
        Vector2D<int>{4 + 8 * cursor_.x, 4 + 16 * cursor_.y};
}

void Terminal::Scroll() {
    if (!show_window_) {
        return;
    }

    Rectangle<int> move_src{
        ToplevelWindow::kTopLeftMargin + Vector2D<int>{4, 4 + 16},
        {8*kCoulumns, 16*(kRows - 1)}
    };
    window_->Move(ToplevelWindow::kTopLeftMargin + Vector2D<int>{4, 4}, move_src);
    FillRectangle(*window_->InnerWriter(),
                  {4, 4 + 16*cursor_.y}, {8*kCoulumns, 16}, {0, 0, 0});
}

Error CopyPageMaps(PageMapEntry* dest, PageMapEntry* src, int part, int start) {
    for (int i = start; i < 512; i++) {
        if (!src[i].bits.present) {
            continue;
        } 
        if (part == 1) {
            dest[i] = src[i];
            dest[i].bits.writable = false;
            continue;
        }
        auto [ table, err ] = NewPageMap();
        if (err) {
            return err;
        }
        dest[i] = src[i]; 
        dest[i].SetPointer(table);

        if (auto err = CopyPageMaps(table, src[i].Pointer(), part - 1, 0)) {
            return err;
        }
    }
    return MAKE_ERROR(Error::kSuccess);
}

WithError<AppLoadInfo> LoadApp(fat::DirectoryEntry& file_entry, Task& task) {
    // 物理フレームを確保してPML4テーブルを作成する
    PageMapEntry* temp_pml4;
    if (auto [ pml4, err ] = SetupPML4(task); err) {
        return { {}, err };
    } else {
        temp_pml4 = pml4;
    }

    // このアプリがロード済みだった場合
    // アプリの階層ページング構造の設定をコピーして呼び出し側に返す
    if (auto it = app_loads->find(&file_entry); it != app_loads->end()) {
        AppLoadInfo app_load = it->second;
        auto err = CopyPageMaps(temp_pml4, app_load.pml4, 4, 256);
        app_load.pml4 = temp_pml4;
        return { app_load, err };
    }

    std::vector<uint8_t> file_buf(file_entry.file_size);
    fat::LoadFile(&file_buf[0], file_buf.size(), file_entry);

    auto elf_header = reinterpret_cast<Elf64_Ehdr*>(&file_buf[0]);
    if (memcmp(elf_header->e_ident, "\x7f" "ELF", 4) != 0) {
        return { {}, MAKE_ERROR(Error::kInvalidFile) };
    }

    auto [ last_addr, err_load ] = LoadELF(elf_header);
    if (err_load) {
        return { {}, err_load };
    }

    AppLoadInfo app_load{last_addr, elf_header->e_entry, temp_pml4};
    app_loads->insert(std::make_pair(&file_entry, app_load));

    if (auto [ pml4, err ] = SetupPML4(task); err) {
        return { app_load, err };
    } else {
        app_load.pml4 = pml4;
    }
    auto err = CopyPageMaps(app_load.pml4, temp_pml4, 4, 256);
    return { app_load, err };
}

Error Terminal::ExecuteFile(fat::DirectoryEntry& file_entry, char* command, char* first_arg) {
    // 今のタスクを取得する
    __asm__("cli");
    auto& task = task_manager->CurrentTask();
    __asm__("sti");

    // アプリを仮想アドレスに配置する (初回はロード、２回目はコピー)
    auto [ app_load, err ] = LoadApp(file_entry, task);
    if (err) {
        return err;
    }

    // 引数用のページを作り、argv を書き込む
    LinearAddress4Level args_frame_addr{0xffff'ffff'ffff'f000};
    if (auto err = SetupPageMaps(args_frame_addr, 1)) {
        return err;
    }
    auto argv = reinterpret_cast<char**>(args_frame_addr.value);
    int argv_len = 32; // argv = 8x32 = 256bytes
    auto argbuf = reinterpret_cast<char*>(args_frame_addr.value + sizeof(char**) * argv_len);
    int argbuf_len = 4096 - sizeof(char**) * argv_len;
    auto argc = MakeArgVector(command, first_arg, argv, argv_len, argbuf, argbuf_len);
    if (argc.error) {
        return argc.error;
    }

    // スタック用のページを作る
    LinearAddress4Level stack_frame_addr{0xffff'ffff'ffff'e000};
    if (auto err = SetupPageMaps(stack_frame_addr, 1)) {
        return err;
    }

    // ターミナルの標準入出力をファイルディスクリプタとして設定する 0~2
    for (int i = 0; i < 3; i++) {
        task.Files().push_back(
            std::make_unique<TerminalFileDescriptor>(task, *this)
        );
    }

    // デマンドページングとファイルマップの範囲を決める
    const uint64_t elf_next_page =
        (app_load.vaddr_end + 4095) & 0xffff'ffff'ffff'f000;
    task.SetDPagingBegin(elf_next_page);
    task.SetDPagingEnd(elf_next_page);
    task.SetFileMapEnd(0xffff'ffff'ffff'e000);

    int ret = CallApp(
        argc.value, argv, 3 << 3 | 3, app_load.entry,
        stack_frame_addr.value + 4096 - 8,
        &task.OSStackPointer()
    );
    task.Files().clear();
    task.FileMaps().clear();

    char s[64];
    sprintf(s, "app exited. ret = %d\n", ret);
    Print(s);

    // アプリ用に作ったページテーブルを片付ける
    if (auto err = CleanPageMaps(LinearAddress4Level{0xffff'8000'0000'0000})) {
        return err;
    }
    return FreePML4(task);
}

void Terminal::ExecuteLine() {
    char* command = &linebuf_[0];
    char* first_arg = strchr(&linebuf_[0], ' ');
    if (first_arg) {
        *first_arg = 0;
        ++first_arg;
    }
    if(strcmp(command, "echo") == 0) {
        if (first_arg) {
            Print(first_arg);
        }
        Print("\n");
    } else if (strcmp(command, "clear") == 0) {
        if (show_window_) {
            FillRectangle(*window_->InnerWriter(),
                          {4, 4}, {8*kCoulumns, 16*kRows}, {0, 0, 0});
        }
        cursor_.y = 0;
    } else if (strcmp(command, "lspci") == 0) {
        char s[64];
        for (int i = 0; i < pci::num_device; ++i) {
            const auto& dev = pci::devices[i];
            auto vendor_id = pci::ReadVendorId(dev.bus, dev.device, dev.function);
            sprintf(s, "%02x:%02x.%d vend=%04x head=%02x class=%02x.%02x.%02x\n",
                    dev.bus, dev.device, dev.function, vendor_id, dev.header_type,
                    dev.class_code.base, dev.class_code.sub, dev.class_code.interface);
            Print(s);
        }
    } else if (strcmp(command, "ls") == 0) {
        if (!first_arg || first_arg[0] == '\0') {
            ListAllEntries(this, fat::boot_volume_image->root_cluster);
        } else {
            auto [ dir, post_slash ] = fat::FindFile(first_arg);
            if (dir == nullptr) {
                Print("No such file or directory: ");
                Print(first_arg);
                Print("\n");
            } else if (dir->attr == fat::Attribute::kDirectory) {
                ListAllEntries(this, dir->FirstCluster());
            } else {
                char name[13];
                fat::FormatName(*dir, name);
                if (post_slash) {
                    Print(name);
                    Print(" is not a directory\n");
                } else {
                    Print(name);
                    Print("\n");
                }
            }
        }
    } else if (strcmp(command, "cat") == 0) {
        if (first_arg == nullptr) {
            Print("usage: cat <file>\n");
            return;
        }
        auto [ file_entry, post_slash ] = fat::FindFile(first_arg);
        if (!file_entry) {
            Print("nosuch file: ");
            Print(first_arg);
            Print("\n");
        } else if (file_entry->attr != fat::Attribute::kDirectory && post_slash) {
            char name[13];
            fat::FormatName(*file_entry, name);
            Print(name);
            Print(" is not a directory\n");
        } else {
            fat::FileDescriptor fd{*file_entry};
            char u8buf[4];

            DrawCursor(false);
            while (true) {
                if (fd.Read(&u8buf[0], 1) != 1) {
                    break;
                }
                const int u8_remain = CountUTF8Size(u8buf[0]) - 1;
                if (u8_remain > 0 && fd.Read(&u8buf[1], u8_remain) != u8_remain) {
                    break;
                }

                const auto [ u32, u8_next ] = ConvertUTF8To32(u8buf);
                Print(u32 ? u32 : U'□');
            }
            DrawCursor(true);
        }
    } else if (strcmp(command, "noterm") == 0) {
        task_manager->NewTask()
            .InitContext(TaskTerminal, reinterpret_cast<int64_t>(first_arg))
            .Wakeup();
    }  else if (strcmp(command, "memstat") == 0){
        const auto p_stat = memory_manager->Stat();

        char s[64];
        sprintf(s, "Phys used: %lu frames (%llu MiD)\n",
                p_stat.allocated_frames,
                p_stat.allocated_frames * kBytesPerFrame / 1024 / 1024);
        Print(s);
        sprintf(s, "Phys total: %lu frames (%llu MiB)\n",
                p_stat.total_frames,
                p_stat.total_frames * kBytesPerFrame / 1024 / 1024);
        Print(s);
    } else if (command[0] != 0) {
        auto [ file_entry, post_slash ] = fat::FindFile(command);
        if (!file_entry) {
            Print("no such command: ");
            Print(command);
            Print("\n");
        } else if (file_entry->attr != fat::Attribute::kDirectory && post_slash){
            char name[13];
            fat::FormatName(*file_entry, name);
            Print(name);
            Print(" is not a directory\n");
        } else if (auto err = ExecuteFile(*file_entry, command, first_arg)) {
            Print("failed to exec file: ");
            Print(err.Name());
            Print("\n");
        }
    }
}

Rectangle<int> Terminal::HistoryUpDown(int direction) {
    if (direction == -1 && cmd_history_index_ >= 0) {
        --cmd_history_index_;
    } else if (direction == 1 && cmd_history_index_ + 1 < cmd_history_.size()) {
        ++cmd_history_index_;
    }

    cursor_.x = 1;
    const auto first_pos = CalcCursorPos();

    Rectangle<int> draw_area{first_pos, {8*(kCoulumns - 1), 16}};
    if (show_window_) {
        FillRectangle(*window_->Writer(), draw_area.pos, draw_area.size, {0, 0, 0});
    }

    const char* history = "";
    if (cmd_history_index_ >= 0) {
        history = &cmd_history_[cmd_history_index_][0];
    }

    strcpy(&linebuf_[0], history);
    // 履歴の次の文字から入力できるようにインデックスを調整する
    linebuf_index_ = strlen(history);

    if (show_window_) {
        WriteString(*window_->Writer(), first_pos, history, {255, 255, 255});
    }
    cursor_.x = linebuf_index_ + 1;
    return draw_area;
}

Rectangle<int> Terminal::InputKey(uint8_t modifier, uint8_t keycode, char ascii) {
    DrawCursor(false);

    Rectangle<int> draw_area{CalcCursorPos(), {8*2, 16}};

    if (ascii == '\n') {
        linebuf_[linebuf_index_] = 0;
        if (linebuf_index_ > 0) {
            cmd_history_.pop_back();
            cmd_history_.push_front(linebuf_);
        }
        linebuf_index_ = 0;
        cmd_history_index_ = -1;

        cursor_.x = 0;
        if (cursor_.y < kRows - 1) {
            ++cursor_.y;
        } else {
            Scroll();
        }
        ExecuteLine();
        Print(">");
        if (show_window_) {
            draw_area.pos = ToplevelWindow::kTopLeftMargin;
            draw_area.size = window_->InnerSize();
        }
    } else if (ascii == '\b') {
        if (cursor_.x > 0) {
            --cursor_.x;
            if (show_window_) {
                FillRectangle(*window_->Writer(), CalcCursorPos(), {8, 16}, {0, 0, 0});
            }
            draw_area.pos = CalcCursorPos();

            if (linebuf_index_ > 0) {
                --linebuf_index_;
            }
        }
    } else if (ascii != 0) {
        if (cursor_.x < kCoulumns - 1 && linebuf_index_ < kLineMax - 1) {
            linebuf_[linebuf_index_] = ascii;
            ++linebuf_index_;
            if (show_window_) {
                WriteAscii(*window_->Writer(), CalcCursorPos(), ascii, {255, 255, 255});
            }
            ++cursor_.x;
        }
    } else if (keycode == 0x51) { // down arrow
        draw_area = HistoryUpDown(-1);
    } else if (keycode == 0x52) { // up arrow
        draw_area = HistoryUpDown(1);
    }

    DrawCursor(true);

    return draw_area;
}

TerminalFileDescriptor::TerminalFileDescriptor(Task& task, Terminal& term) 
    : task_{task}, term_{term} {}

size_t TerminalFileDescriptor::Read(void* buf, size_t len) {
    char* bufc = reinterpret_cast<char*>(buf);

    while (true) {
        __asm__("cli");
        auto msg = task_.ReceiveMessage();
        if (!msg) {
            task_.Sleep();
            continue;
        }
        __asm__("sti");

        if (msg->type != Message::kKeyPush || !msg->arg.keyboard.press) {
            continue;
        }
        if (msg->arg.keyboard.modifier & (kLControlBitMask | kRControlBitMask)) {
            char s[3] = "^ ";
            s[1] = toupper(msg->arg.keyboard.ascii);
            term_.Print(s);
            if (msg->arg.keyboard.keycode == 7 /* D */) {
                return 0; // EOT
            }
            continue;
        }

        bufc[0] = msg->arg.keyboard.ascii;
        term_.Print(bufc, 1);
        return 1;
    }
}

size_t TerminalFileDescriptor::Write(const void* buf, size_t len) {
    term_.Print(reinterpret_cast<const char*>(buf), len);
    return len;
}

std::map<uint64_t, Terminal*>* terminals;

void TaskTerminal(uint64_t task_id, int64_t data) {
    const char* command_line = reinterpret_cast<char*>(data);
    const bool show_window = command_line == nullptr;

    __asm__("cli");
    Task& task = task_manager->CurrentTask();
    Terminal* terminal = new Terminal{task_id, show_window};
    if (show_window) {
        // コンストラクタの中の Print が sti するので、もう一度 cli する
        __asm__("cli");
        layer_manager->Move(terminal->LayerID(), kTerminalInitialPos);
        layer_task_map->insert(std::make_pair(terminal->LayerID(), task_id));
        active_layer->Activate(terminal->LayerID());
    }
    (*terminals)[task_id] = terminal;
    __asm__("sti");

    if (command_line) {
        for (int i = 0; command_line[i] != '\0'; ++i) {
            terminal->InputKey(0, 0, command_line[i]);
        }
        terminal->InputKey(0, 0, '\n');
    }

    auto add_blink_timer = [task_id](unsigned long t) {
        timer_manager->AddTimer(Timer{t + static_cast<int>(kTimerFreq * 0.5), 1, task_id});
    };
    add_blink_timer(timer_manager->CurrentTick());

    bool window_isactive = false;

    while (true) {
        __asm__("cli");
        auto msg = task.ReceiveMessage();
        if (!msg) {
            task.Sleep();
            __asm__("sti");
            continue;
        }
        __asm__("sti");

        switch (msg->type) {
            case Message::kTimerTimeout:
                add_blink_timer(msg->arg.timer.timeout);
                if (show_window && window_isactive) {
                    const auto area = terminal->BlinkCursor();
                    Message msg = MakeLayerMessage(
                        task_id, terminal->LayerID(), LayerOperation::DrawArea, area);
                    __asm__("cli");
                    task_manager->SendMessage(1, msg);
                    __asm__("sti");
                }               
            break;
        case Message::kKeyPush:
            if (msg->arg.keyboard.press) {
                const auto area = terminal->InputKey(
                    msg->arg.keyboard.modifier,
                    msg->arg.keyboard.keycode,
                    msg->arg.keyboard.ascii
                );
                if (show_window) {
                    Message msg = MakeLayerMessage(
                        task_id, terminal->LayerID(), LayerOperation::DrawArea, area);
                    __asm__("cli");
                    task_manager->SendMessage(1, msg);
                    __asm__("sti");
                }
            }
            break;
        case Message::kWindowActive:
            window_isactive = msg->arg.window_active.activate;
            break;
        default:
            break;
        }
    }
}

