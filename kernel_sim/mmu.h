#ifndef MMU_H
#define MMU_H

#include <array>
#include <map>
#include <random>
#include <string>
#include <vector>

// Memoria física: 64 KiB con páginas de 8 KiB → 8 marcos (0..7).
constexpr int RAM_SIZE_KB = 64;
constexpr int PAGE_SIZE_KB = 8;
constexpr int NUM_FRAMES = 8;
constexpr int MAX_RESIDENT_FRAMES = 3;

static_assert(RAM_SIZE_KB / PAGE_SIZE_KB == NUM_FRAMES,
              "64 KiB / 8 KiB debe producir 8 marcos");
static_assert(MAX_RESIDENT_FRAMES <= NUM_FRAMES,
              "el cupo local de un proceso no puede exceder la RAM");

enum class ReplacementPolicy {
    FIFO,
    LRU
};

struct Frame {
    bool is_free = true;
    int pid = -1;
    int page_number = -1;
};

struct PageTableEntry {
    int frame_number = -1;
    bool present = false;       // Bit P: 0 = no residente
    int load_tick = -1;
    int last_used_tick = -1;
};

struct PageTable {
    int pid = -1;
    std::string process_name;
    int size_kb = 0;
    int total_pages = 0;
    int resident_frames = 0;
    std::vector<PageTableEntry> entries;
    std::vector<int> ref_string;
};

struct MemoryEvent {
    int tick = 0;
    int pid = 0;
    std::string process_name;
    int requested_page = 0;
    bool is_hit = false;
    bool is_replacement = false;
    ReplacementPolicy policy = ReplacementPolicy::FIFO;
    int frame_number = -1;
    int victim_pid = -1;
    int victim_page = -1;
    int victim_info_tick = -1;
};

// Subsistema desacoplado. No toma el mutex del sistema: el llamador sincroniza.
class MemoryManager {
public:
    MemoryManager();

    void setPolicy(ReplacementPolicy policy);
    ReplacementPolicy getPolicy() const;

    void registerProcess(int pid, const std::string& name, int burst_time, int tam_kb);
    void accessPage(int pid, int ref_index, int current_tick);
    void freeProcessFrames(int pid);

    bool hasProcess(int pid) const;
    PageTable getPageTable(int pid) const;
    std::array<Frame, NUM_FRAMES> getRamSnapshot() const;
    std::vector<MemoryEvent> getEventLog() const;

    int total_hits = 0;
    int total_faults = 0;
    int total_replacements = 0;

private:
    ReplacementPolicy policy_ = ReplacementPolicy::FIFO;
    std::array<Frame, NUM_FRAMES> ram_{};
    std::map<int, PageTable> page_tables_;
    std::vector<MemoryEvent> event_log_;
    std::mt19937 rng_;

    int findFreeFrame() const;
    int chooseVictimPage(const PageTable& pt) const;
    bool isBetterVictim(const PageTableEntry& candidate, int candidate_page,
                        const PageTableEntry& current, int current_page) const;

    void recordEvent(const PageTable& pt, int tick, int requested_page, bool is_hit,
                     bool is_replacement, int frame_number, int victim_pid,
                     int victim_page, int victim_info_tick);

    void commitPage(PageTable& pt, int page, int frame, int current_tick,
                    bool is_replacement, int victim_pid, int victim_page,
                    int victim_info_tick);

    bool replaceLocal(PageTable& pt, int requested_page, int current_tick);
    bool stealForeignFrame(PageTable& pt, int requested_page, int current_tick);
    void releaseFrameOwner(int frame, int& victim_page, int& victim_info_tick);
};

#endif // MMU_H
