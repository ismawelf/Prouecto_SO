#include "mmu.h"
#include <chrono>
#include <climits>
#include <cmath>
#include <stdexcept>

MemoryManager::MemoryManager()
    : policy_(ReplacementPolicy::FIFO),
      total_references_(0),
      page_hits_(0),
      page_faults_(0),
      total_replacements_(0) {
    // Sembrar generador Mersenne Twister con entropía del sistema y reloj de alta resolución
    std::random_device rd;
    auto now_seed = static_cast<unsigned int>(
        std::chrono::high_resolution_clock::now().time_since_epoch().count()
    );
    rng_.seed(rd() ^ now_seed);
}

void MemoryManager::setPolicy(ReplacementPolicy policy) {
    policy_ = policy;
}

ReplacementPolicy MemoryManager::getPolicy() const {
    return policy_;
}

void MemoryManager::registerProcess(int pid, const std::string& name, int size_kb, int burst_time) {
    PageTable pt;
    pt.pid = pid;
    pt.process_name = name;
    pt.size_kb = size_kb;

    // Cálculo exacto de páginas lógicas: ceil(tam_kb / 8.0)
    pt.total_pages = static_cast<int>(std::ceil(static_cast<double>(size_kb) / PAGE_SIZE_KB));
    if (pt.total_pages < 1) {
        pt.total_pages = 1;
    }

    pt.resident_frames = 0;
    // Todas las entradas nacen con Bit de Presencia (P) = 0 y sin marco asignado
    pt.entries.assign(pt.total_pages, PageTableEntry{});

    // Generar secuencia de referencias aleatoria de longitud igual al burst_time
    // con valores en [0, total_pages - 1]
    pt.ref_string.resize(burst_time);
    std::uniform_int_distribution<int> dist(0, pt.total_pages - 1);
    for (int i = 0; i < burst_time; ++i) {
        pt.ref_string[i] = dist(rng_);
    }

    page_tables_[pid] = std::move(pt);
}

int MemoryManager::findFreeFrame() const {
    for (int i = 0; i < NUM_FRAMES; ++i) {
        if (ram_[i].is_free) {
            return i;
        }
    }
    return -1;
}

int MemoryManager::selectLocalVictimPage(const PageTable& pt) const {
    int victim_page = -1;
    int best_metric = INT_MAX;
    int best_tiebreak = INT_MAX;

    for (int p = 0; p < pt.total_pages; ++p) {
        const auto& entry = pt.entries[p];
        if (!entry.present) {
            continue;
        }

        // FIFO evalúa el tick de carga más antiguo; LRU evalúa el tick de último uso más antiguo
        int metric = (policy_ == ReplacementPolicy::FIFO) ? entry.load_tick : entry.last_used_tick;
        int tiebreak = entry.load_tick;

        if (metric < best_metric || (metric == best_metric && tiebreak < best_tiebreak)) {
            best_metric = metric;
            best_tiebreak = tiebreak;
            victim_page = p;
        }
    }
    return victim_page;
}

int MemoryManager::selectGlobalFallbackFrame(int exclude_pid) const {
    int victim_frame = -1;
    int best_metric = INT_MAX;
    int best_tiebreak = INT_MAX;

    for (int f = 0; f < NUM_FRAMES; ++f) {
        if (ram_[f].is_free || ram_[f].pid == exclude_pid) {
            continue;
        }
        auto it = page_tables_.find(ram_[f].pid);
        if (it == page_tables_.end()) {
            continue;
        }
        const auto& entry = it->second.entries[ram_[f].page_number];
        int metric = (policy_ == ReplacementPolicy::FIFO) ? entry.load_tick : entry.last_used_tick;
        int tiebreak = entry.load_tick;

        if (metric < best_metric || (metric == best_metric && tiebreak < best_tiebreak)) {
            best_metric = metric;
            best_tiebreak = tiebreak;
            victim_frame = f;
        }
    }
    return victim_frame;
}

MemoryEvent MemoryManager::accessPage(int pid, int ref_index, int current_tick) {
    MemoryEvent ev;
    ev.tick = current_tick;
    ev.pid = pid;
    ev.policy = policy_;

    auto it = page_tables_.find(pid);
    if (it == page_tables_.end()) {
        return ev;
    }

    PageTable& pt = it->second;
    ev.process_name = pt.process_name;

    if (ref_index < 0 || ref_index >= static_cast<int>(pt.ref_string.size())) {
        return ev;
    }

    int requested_page = pt.ref_string[ref_index];
    ev.requested_page = requested_page;
    total_references_++;

    PageTableEntry& entry = pt.entries[requested_page];

    // ------------------------------------------------------------------------
    // CASO 1: Bit de Presencia P == 1 -> PAGE HIT
    // ------------------------------------------------------------------------
    if (entry.present) {
        page_hits_++;
        entry.last_used_tick = current_tick; // Actualizar marca de último uso (clave para LRU)

        ev.is_hit = true;
        ev.frame_number = entry.frame_number;
        ev.is_replacement = false;
        event_log_.push_back(ev);
        return ev;
    }

    // ------------------------------------------------------------------------
    // CASO 2: Bit de Presencia P == 0 -> PAGE FAULT
    // ------------------------------------------------------------------------
    page_faults_++;
    ev.is_hit = false;

    // 2A. Si el proceso ocupa menos de MAX_RESIDENT_FRAMES (3), intentar asignar marco FREE
    if (pt.resident_frames < MAX_RESIDENT_FRAMES) {
        int free_frame = findFreeFrame();
        if (free_frame != -1) {
            ram_[free_frame].is_free = false;
            ram_[free_frame].pid = pid;
            ram_[free_frame].page_number = requested_page;

            entry.present = true;
            entry.frame_number = free_frame;
            entry.load_tick = current_tick;
            entry.last_used_tick = current_tick;
            pt.resident_frames++;

            ev.frame_number = free_frame;
            ev.is_replacement = false;
            event_log_.push_back(ev);
            return ev;
        }

        // Caso borde defensivo: la RAM global (8 marcos) está llena antes de alcanzar cuota 3
        if (pt.resident_frames == 0) {
            int fallback_frame = selectGlobalFallbackFrame(pid);
            if (fallback_frame != -1) {
                int v_pid = ram_[fallback_frame].pid;
                int v_page = ram_[fallback_frame].page_number;
                PageTable& v_pt = page_tables_[v_pid];
                PageTableEntry& v_entry = v_pt.entries[v_page];

                ev.victim_metric_tick = (policy_ == ReplacementPolicy::FIFO)
                                            ? v_entry.load_tick
                                            : v_entry.last_used_tick;
                v_entry.present = false;
                v_entry.frame_number = -1;
                if (v_pt.resident_frames > 0) {
                    v_pt.resident_frames--;
                }

                ram_[fallback_frame].is_free = false;
                ram_[fallback_frame].pid = pid;
                ram_[fallback_frame].page_number = requested_page;

                entry.present = true;
                entry.frame_number = fallback_frame;
                entry.load_tick = current_tick;
                entry.last_used_tick = current_tick;
                pt.resident_frames++;
                total_replacements_++;

                ev.frame_number = fallback_frame;
                ev.is_replacement = true;
                ev.is_global_fallback = true;
                ev.victim_pid = v_pid;
                ev.victim_page = v_page;
                event_log_.push_back(ev);
                return ev;
            }
        }
        // Si tiene al menos 1 marco propio y la RAM global está llena, cae al reemplazo local
    }

    // 2B. Cuota llena (3 marcos) o RAM global sin marcos libres: REEMPLAZO LOCAL (FIFO / LRU)
    int victim_page = selectLocalVictimPage(pt);
    if (victim_page != -1) {
        PageTableEntry& victim = pt.entries[victim_page];
        int victim_frame = victim.frame_number;

        ev.victim_metric_tick = (policy_ == ReplacementPolicy::FIFO)
                                    ? victim.load_tick
                                    : victim.last_used_tick;

        // Expulsar página víctima (Bit P = 0)
        victim.present = false;
        victim.frame_number = -1;

        // Cargar nueva página en el marco liberado (Bit P = 1)
        ram_[victim_frame].is_free = false;
        ram_[victim_frame].pid = pid;
        ram_[victim_frame].page_number = requested_page;

        entry.present = true;
        entry.frame_number = victim_frame;
        entry.load_tick = current_tick;
        entry.last_used_tick = current_tick;

        total_replacements_++;

        ev.frame_number = victim_frame;
        ev.is_replacement = true;
        ev.is_global_fallback = false;
        ev.victim_pid = pid;
        ev.victim_page = victim_page;
        event_log_.push_back(ev);
    }

    return ev;
}

void MemoryManager::freeProcessFrames(int pid) {
    // Liberar inmediatamente los marcos físicos en la RAM pasándolos a FREE
    for (int f = 0; f < NUM_FRAMES; ++f) {
        if (!ram_[f].is_free && ram_[f].pid == pid) {
            ram_[f].is_free = true;
            ram_[f].pid = -1;
            ram_[f].page_number = -1;
        }
    }

    // Actualizar la Tabla de Páginas del proceso (todos los bits de presencia a 0)
    auto it = page_tables_.find(pid);
    if (it != page_tables_.end()) {
        PageTable& pt = it->second;
        for (auto& entry : pt.entries) {
            entry.present = false;
            entry.frame_number = -1;
        }
        pt.resident_frames = 0;
    }
}

const std::array<Frame, NUM_FRAMES>& MemoryManager::getFrames() const {
    return ram_;
}

bool MemoryManager::hasPageTable(int pid) const {
    return page_tables_.find(pid) != page_tables_.end();
}

const PageTable& MemoryManager::getPageTable(int pid) const {
    auto it = page_tables_.find(pid);
    if (it == page_tables_.end()) {
        throw std::out_of_range("PID no registrado en la MMU");
    }
    return it->second;
}

const std::map<int, PageTable>& MemoryManager::getAllPageTables() const {
    return page_tables_;
}

const std::vector<MemoryEvent>& MemoryManager::getEventLog() const {
    return event_log_;
}

int MemoryManager::getUsedFrameCount() const {
    int count = 0;
    for (const auto& frame : ram_) {
        if (!frame.is_free) {
            count++;
        }
    }
    return count;
}

int MemoryManager::getTotalReferences() const {
    return total_references_;
}

int MemoryManager::getPageHits() const {
    return page_hits_;
}

int MemoryManager::getPageFaults() const {
    return page_faults_;
}

int MemoryManager::getTotalReplacements() const {
    return total_replacements_;
}
