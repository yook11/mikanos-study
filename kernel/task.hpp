#pragma once

#include <cstddef>
#include <cstdint>
#include <array>
#include <vector>
#include <memory>
#include <deque>
#include <optional>

#include "error.hpp"
#include "message.hpp"
#include "fat.hpp"

struct TaskContext {
  uint64_t cr3, rip, rflags, reserved1; // offset 0x00
  uint64_t cs, ss, fs, gs; // offset 0x20
  uint64_t rax, rbx, rcx, rdx, rdi, rsi, rsp, rbp; // offset 0x40
  uint64_t r8, r9, r10, r11, r12, r13, r14, r15; // offset 0x80
  std::array<uint8_t, 512> fxsave_area; // offset 0xc0
} __attribute__((packed));

struct FileMapping {
    int fd;
    uint64_t vaddr_begin, vaddr_end; // 仮想アドレスの始まりと終わり
};

using TaskFunc = void (uint64_t, int64_t);

class Task {
    public:
        static const int kDefaultLevel = 1;
        static const size_t kDefaultStackBytes = 4096;
        Task(uint64_t id);
        Task& InitContext(TaskFunc* f, int64_t data);
        TaskContext& Context();
        uint64_t ID() const;
        Task& Sleep();
        Task& Wakeup();
        void SendMessage(const Message& msg);
        std::optional<Message> ReceiveMessage();
        bool Running();
        unsigned int Level();
        uint64_t& OSStackPointer(); 
        std::vector<std::unique_ptr<::FileDescriptor>>& Files();
        uint64_t DPagingBegin() const;
        void SetDPagingBegin(uint64_t v);
        uint64_t DPagingEnd() const;
        void SetDPagingEnd(uint64_t v);
        uint64_t FileMapEnd() const;
        void SetFileMapEnd(uint64_t v);
        std::vector<FileMapping>& FileMaps();
    
    private:
        uint64_t id_;
        std::vector<uint64_t> stack_;
        alignas(16) TaskContext context_;
        std::deque<Message> msgs_;
        unsigned int level_{kDefaultLevel};
        bool running_{false};
        uint64_t os_stack_ptr_;
        std::vector<std::unique_ptr<::FileDescriptor>> files_{};
        uint64_t dpaging_begin_{0}, dpaging_end_{0};
        uint64_t file_map_end_{0};
        std::vector<FileMapping> file_maps_{};

        Task& SetLevel(int level) { level_ = level; return *this; }
        Task& SetRunning(bool running) { running_ = running; return *this; }

        friend class TaskManager;
};

class TaskManager {
    public:
        // level: 0 = lowest, kMaxLevel = height
        static const int kMaxLevel = 3;
    
        TaskManager();
        Task& NewTask();
        void SwitchTask(const TaskContext& current_ctx);

        void Sleep(Task* task);
        Error Sleep(uint64_t id);
        void Wakeup(Task* task, int level = -1);
        Error Wakeup(uint64_t id, int level = -1);
        Task& CurrentTask();
        Error SendMessage(uint64_t id, const Message& msg);
    
    private:
        std::vector<std::unique_ptr<Task>> tasks_{};
        uint64_t latest_id_{0};
        std::array<std::deque<Task*> , kMaxLevel + 1> running_{};
        int current_level_ {kMaxLevel};
        bool level_changed_{false};

        void ChangeLevelRunning(Task* task, int level);
        Task* RotateCurrentRunQueue(bool current_sleep);
};

extern TaskManager* task_manager;
const uint64_t kMainTaskID = 1;

extern TaskContext task_b_ctx, task_a_ctx;

void InitializeTask();