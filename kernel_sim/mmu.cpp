#include "mmu.h"

#include <cmath>

MemoryManager::MemoryManager()
    : rng_(std::random_device{}()) {}

void MemoryManager::setPolicy(ReplacementPolicy policy) {
    policy_ = policy;
}

ReplacementPolicy MemoryManager::getPolicy() const {
    return policy_;
}

void MemoryManager::registerProcess(int pid, const std::string& name, int burst_time, int tam_kb) {
    if (hasProcess(pid)) {
        freeProcessFrames(pid);
    }

    if (burst_time < 0) {
        burst_time = 0;
    }

    int total_pages = static_cast<int>(std::ceil(static_cast<double>(tam_kb) / 8.0));
    if (total_pages < 1) {
        total_pages = 1;
    }

    PageTable pt;
    pt.pid = pid;
    pt.process_name = name;
    pt.size_kb = tam_kb;
    pt.total_pages = total_pages;
    pt.resident_frames = 0;
    pt.entries.assign(static_cast<size_t>(total_pages), PageTableEntry{});

    pt.ref_string.reserve(static_cast<size_t>(burst_time));
    if (burst_time > 0) {
        std::uniform_int_distribution<int> dist(0, total_pages - 1);
        for (int i = 0; i < burst_time; ++i) {
            pt.ref_string.push_back(dist(rng_));
        }
    }

    page_tables_[pid] = std::move(pt);
}

void MemoryManager::accessPage(int pid, int ref_index, int current_tick) {
    auto it = page_tables_.find(pid);
    if (it == page_tables_.end()) {
        return;
    }

    PageTable& pt = it->second;
    if (ref_index < 0 || static_cast<size_t>(ref_index) >= pt.ref_string.size()) {
        return;
    }

    const int requested_page = pt.ref_string[static_cast<size_t>(ref_index)];
    if (requested_page < 0 || requested_page >= pt.total_pages) {
        return;
    }

    PageTableEntry& entry = pt.entries[static_cast<size_t>(requested_page)];
    if (entry.present) {
        ++total_hits;
        entry.last_used_tick = current_tick;
        recordEvent(pt, current_tick, requested_page, true, false, entry.frame_number, -1, -1, -1);
        return;
    }

    ++total_faults;

    if (pt.resident_frames < MAX_RESIDENT_FRAMES) {
        const int free_frame = findFreeFrame();
        if (free_frame >= 0) {
            commitPage(pt, requested_page, free_frame, current_tick, false, -1, -1, -1);
            ++pt.resident_frames;
            return;
        }

        // RAM llena por otros procesos antes de agotar el cupo local.
        if (pt.resident_frames > 0 && replaceLocal(pt, requested_page, current_tick)) {
            return;
        }
        stealForeignFrame(pt, requested_page, current_tick);
        return;
    }

    replaceLocal(pt, requested_page, current_tick);
}

void MemoryManager::freeProcessFrames(int pid) {
    for (auto& frame : ram_) {
        if (!frame.is_free && frame.pid == pid) {
            frame.is_free = true;
            frame.pid = -1;
            frame.page_number = -1;
        }
    }

    auto it = page_tables_.find(pid);
    if (it == page_tables_.end()) {
        return;
    }

    for (auto& entry : it->second.entries) {
        entry.present = false;
        entry.frame_number = -1;
    }
    it->second.resident_frames = 0;
}

bool MemoryManager::hasProcess(int pid) const {
    return page_tables_.find(pid) != page_tables_.end();
}

PageTable MemoryManager::getPageTable(int pid) const {
    auto it = page_tables_.find(pid);
    if (it == page_tables_.end()) {
        return PageTable{};
    }
    return it->second;
}

std::array<Frame, NUM_FRAMES> MemoryManager::getRamSnapshot() const {
    return ram_;
}

std::vector<MemoryEvent> MemoryManager::getEventLog() const {
    return event_log_;
}

int MemoryManager::findFreeFrame() const {
    for (int i = 0; i < NUM_FRAMES; ++i) {
        if (ram_[static_cast<size_t>(i)].is_free) {
            return i;
        }
    }
    return -1;
}

bool MemoryManager::isBetterVictim(const PageTableEntry& candidate, int candidate_page,
                                   const PageTableEntry& current, int current_page) const {
    if (policy_ == ReplacementPolicy::LRU) {
        if (candidate.last_used_tick != current.last_used_tick) {
            return candidate.last_used_tick < current.last_used_tick;
        }
        if (candidate.load_tick != current.load_tick) {
            return candidate.load_tick < current.load_tick;
        }
        return candidate_page < current_page;
    }

    if (candidate.load_tick != current.load_tick) {
        return candidate.load_tick < current.load_tick;
    }
    return candidate_page < current_page;
}

int MemoryManager::chooseVictimPage(const PageTable& pt) const {
    int best = -1;
    for (int page = 0; page < pt.total_pages; ++page) {
        const PageTableEntry& entry = pt.entries[static_cast<size_t>(page)];
        if (!entry.present) {
            continue;
        }
        if (best < 0 ||
            isBetterVictim(entry, page, pt.entries[static_cast<size_t>(best)], best)) {
            best = page;
        }
    }
    return best;
}

void MemoryManager::recordEvent(const PageTable& pt, int tick, int requested_page, bool is_hit,
                                bool is_replacement, int frame_number, int victim_pid,
                                int victim_page, int victim_info_tick) {
    MemoryEvent event;
    event.tick = tick;
    event.pid = pt.pid;
    event.process_name = pt.process_name;
    event.requested_page = requested_page;
    event.is_hit = is_hit;
    event.is_replacement = is_replacement;
    event.policy = policy_;
    event.frame_number = frame_number;
    event.victim_pid = victim_pid;
    event.victim_page = victim_page;
    event.victim_info_tick = victim_info_tick;
    event_log_.push_back(event);
}

void MemoryManager::commitPage(PageTable& pt, int page, int frame, int current_tick,
                               bool is_replacement, int victim_pid, int victim_page,
                               int victim_info_tick) {
    Frame& slot = ram_[static_cast<size_t>(frame)];
    slot.is_free = false;
    slot.pid = pt.pid;
    slot.page_number = page;

    PageTableEntry& entry = pt.entries[static_cast<size_t>(page)];
    entry.present = true;
    entry.frame_number = frame;
    entry.load_tick = current_tick;
    entry.last_used_tick = current_tick;

    recordEvent(pt, current_tick, page, false, is_replacement, frame, victim_pid, victim_page,
                victim_info_tick);
}

bool MemoryManager::replaceLocal(PageTable& pt, int requested_page, int current_tick) {
    const int victim_page = chooseVictimPage(pt);
    if (victim_page < 0) {
        return false;
    }

    PageTableEntry& victim = pt.entries[static_cast<size_t>(victim_page)];
    const int frame = victim.frame_number;
    if (frame < 0 || frame >= NUM_FRAMES) {
        return false;
    }

    const int victim_info = (policy_ == ReplacementPolicy::LRU) ? victim.last_used_tick
                                                                : victim.load_tick;
    victim.present = false;
    victim.frame_number = -1;

    commitPage(pt, requested_page, frame, current_tick, true, pt.pid, victim_page, victim_info);
    ++total_replacements;
    return true;
}

void MemoryManager::releaseFrameOwner(int frame, int& victim_page, int& victim_info_tick) {
    Frame& slot = ram_[static_cast<size_t>(frame)];
    victim_page = slot.page_number;
    victim_info_tick = -1;

    auto it = page_tables_.find(slot.pid);
    if (it == page_tables_.end()) {
        return;
    }

    PageTable& owner = it->second;
    if (slot.page_number < 0 || slot.page_number >= owner.total_pages) {
        return;
    }

    PageTableEntry& entry = owner.entries[static_cast<size_t>(slot.page_number)];
    victim_info_tick = (policy_ == ReplacementPolicy::LRU) ? entry.last_used_tick : entry.load_tick;
    if (!entry.present || entry.frame_number != frame) {
        return;
    }

    entry.present = false;
    entry.frame_number = -1;
    if (owner.resident_frames > 0) {
        --owner.resident_frames;
    }
}

bool MemoryManager::stealForeignFrame(PageTable& pt, int requested_page, int current_tick) {
    int best_frame = -1;
    PageTableEntry best_entry{};

    for (int frame = 0; frame < NUM_FRAMES; ++frame) {
        const Frame& slot = ram_[static_cast<size_t>(frame)];
        if (slot.is_free || slot.pid == pt.pid) {
            continue;
        }

        PageTableEntry candidate{};
        auto it = page_tables_.find(slot.pid);
        if (it != page_tables_.end() && slot.page_number >= 0 &&
            slot.page_number < it->second.total_pages) {
            const PageTableEntry& entry = it->second.entries[static_cast<size_t>(slot.page_number)];
            if (entry.present && entry.frame_number == frame) {
                candidate = entry;
            }
        }

        // Marco sin dueño coherente: se prefiere para no devolver un marco inválido.
        if (!candidate.present) {
            candidate.load_tick = -1;
            candidate.last_used_tick = -1;
        }

        // El índice de marco desempata; la página lógica no se compara entre procesos.
        if (best_frame < 0 || isBetterVictim(candidate, frame, best_entry, best_frame)) {
            best_frame = frame;
            best_entry = candidate;
        }
    }

    if (best_frame < 0) {
        return false;
    }

    const int victim_pid = ram_[static_cast<size_t>(best_frame)].pid;
    int victim_page = -1;
    int victim_info = -1;
    releaseFrameOwner(best_frame, victim_page, victim_info);
    commitPage(pt, requested_page, best_frame, current_tick, true, victim_pid, victim_page,
               victim_info);
    ++pt.resident_frames;
    ++total_replacements;
    return true;
}
