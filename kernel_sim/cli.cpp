#include "cli.h"
#include "system_state.h"
#include <iostream>
#include <sstream>
#include <fstream>
#include <vector>
#include <iomanip>
#include <cctype>
#include <climits>
#include <algorithm>
#include <stdexcept>

// Calcula longitud visual en caracteres UTF-8 (evita desalineación con tildes en std::setw)
static size_t utf8Length(const std::string& s) {
    size_t count = 0;
    for (unsigned char c : s) {
        if ((c & 0xC0) != 0x80) {
            ++count;
        }
    }
    return count;
}

static std::string padVisualRight(const std::string& s, size_t width) {
    size_t len = utf8Length(s);
    if (len >= width) return s;
    return s + std::string(width - len, ' ');
}

static void trimString(std::string& s) {
    size_t p1 = s.find_first_not_of(" \t\r\n");
    size_t p2 = s.find_last_not_of(" \t\r\n");
    s = (p1 == std::string::npos) ? "" : s.substr(p1, p2 - p1 + 1);
}

// Parseo estricto de enteros: sin letras ni espacios internos; evita desbordamientos
static bool parseIntStrict(const std::string& s, int& out) {
    if (s.empty()) return false;
    size_t start = (s[0] == '-') ? 1 : 0;
    if (start == 1 && s.length() == 1) return false;
    for (size_t i = start; i < s.length(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(s[i]))) return false;
    }
    try {
        long long val = std::stoll(s);
        if (val < INT_MIN || val > INT_MAX) return false;
        out = static_cast<int>(val);
        return true;
    } catch (const std::out_of_range&) {
        return false;
    } catch (const std::invalid_argument&) {
        return false;
    }
}

// Comandos individuales
static void cmd_create(const std::vector<std::string>& tokens) {
    if (tokens.size() < 4 || tokens.size() > 5) {
        std::cout << "[ERROR DE SINTAXIS]: Parámetros insuficientes o excesivos.\n"
                  << "Uso correcto: create <nombre> <burst> <tam_kb> [prio]\n";
        return;
    }

    std::string name = tokens[1];
    if (name.empty() ||
        std::any_of(name.begin(), name.end(), [](unsigned char c) { return std::isspace(c); })) {
        std::cout << "[ERROR DE FORMATO]: El nombre del proceso no puede estar vacío ni contener espacios.\n";
        return;
    }

    int burst = 0;
    if (!parseIntStrict(tokens[2], burst)) {
        std::cout << "[ERROR DE TIPO]: La ráfaga (burst) debe ser un entero positivo.\n";
        return;
    }
    if (burst <= 0) {
        std::cout << "[ERROR DE RANGO]: La ráfaga (burst) debe ser mayor a 0.\n";
        return;
    }

    int tam_kb = 0;
    if (!parseIntStrict(tokens[3], tam_kb)) {
        std::cout << "[ERROR DE TIPO]: El tamaño en KB debe ser un entero positivo.\n";
        return;
    }
    if (tam_kb <= 0) {
        std::cout << "[ERROR DE RANGO]: El tamaño en KB debe ser mayor a 0.\n";
        return;
    }

    int priority = 3;
    if (tokens.size() == 5) {
        if (!parseIntStrict(tokens[4], priority)) {
            std::cout << "[ERROR DE TIPO]: La prioridad debe ser un entero entre 1 y 5.\n";
            return;
        }
        if (priority < 1 || priority > 5) {
            std::cout << "[ERROR DE RANGO]: La prioridad debe estar en el rango de 1 a 5.\n";
            return;
        }
    }

    pthread_mutex_lock(&g_system.mutex);
    PCB pcb;
    pcb.pid = g_system.next_pid++;
    pcb.name = name;
    pcb.priority = priority;
    pcb.arrival_time = g_system.clock_ticks;
    pcb.initial_burst = burst;
    pcb.remaining_burst = burst;

    if (pcb.arrival_time <= g_system.clock_ticks) {
        pcb.state = ProcessState::READY;
        g_system.ready_queue.push_back(pcb.pid);
    } else {
        pcb.state = ProcessState::NEW;
    }

    g_system.process_table[pcb.pid] = pcb;
    g_system.mmu.registerProcess(pcb.pid, pcb.name, burst, tam_kb);
    int total_pages = g_system.mmu.getPageTable(pcb.pid).total_pages;

    if (pcb.state == ProcessState::READY) {
        std::cout << "[OK]: Proceso '" << name << "' creado con PID " << pcb.pid
                  << " | Tamaño: " << tam_kb << " KB (" << total_pages
                  << " páginas lógicas) | Burst: " << burst
                  << " ticks | Estado: READY (tick " << pcb.arrival_time << ").\n";
    } else {
        std::cout << "[OK]: Proceso '" << name << "' creado con PID " << pcb.pid
                  << " | Tamaño: " << tam_kb << " KB (" << total_pages
                  << " páginas lógicas) | Burst: " << burst
                  << " ticks | Estado: NEW (llegada en tick " << pcb.arrival_time << ").\n";
    }
    pthread_mutex_unlock(&g_system.mutex);
}
static void cmd_edit(const std::vector<std::string>& tokens) {
    // 1. Validar sintaxis: edit <PID> arrival <nuevo_tiempo>
    if (tokens.size() != 4 || tokens[2] != "arrival") {
        std::cout << "[ERROR DE SINTAXIS]: Uso correcto: edit <PID> arrival <nuevo_tiempo>\n";
        return;
    }

    // 2. Validar tipos
    int pid = 0;
    int new_time = 0;
    if (!parseIntStrict(tokens[1], pid) || !parseIntStrict(tokens[3], new_time)) {
        std::cout << "[ERROR DE TIPO]: El PID y el nuevo tiempo deben ser números enteros positivos.\n";
        return;
    }

    if (new_time < 0) {
        std::cout << "[ERROR DE RANGO]: El Arrival Time no puede ser negativo.\n";
        return;
    }

    // 3. Entrar a la sección crítica (MUTEX)
    pthread_mutex_lock(&g_system.mutex);
    
    // 4. Verificar existencia del PID
    if (g_system.process_table.find(pid) == g_system.process_table.end()) {
        std::cout << "[ERROR]: El PID " << pid << " no existe en el sistema.\n";
        pthread_mutex_unlock(&g_system.mutex);
        return;
    }

    auto& pcb = g_system.process_table[pid];
    
    // 5. Validar estado (Protección vital: no editar si ya pasó por la CPU)
    if (pcb.start_time != -1 || pcb.state == ProcessState::TERMINATED) {
        std::cout << "[ERROR DE ESTADO]: No se puede editar el Arrival Time de un proceso que ya inició su ejecución.\n";
        pthread_mutex_unlock(&g_system.mutex);
        return;
    }

    // 6. Aplicar la actualización y ajustar ciclo de vida NEW/READY
    int old_time = pcb.arrival_time;
    pcb.arrival_time = new_time;

    if (pcb.arrival_time > g_system.clock_ticks) {
        if (pcb.state != ProcessState::NEW) {
            auto it = std::find(g_system.ready_queue.begin(), g_system.ready_queue.end(), pid);
            if (it != g_system.ready_queue.end()) {
                g_system.ready_queue.erase(it);
            }
            pcb.state = ProcessState::NEW;
        }
    } else if (pcb.state == ProcessState::NEW) {
        pcb.state = ProcessState::READY;
        g_system.ready_queue.push_back(pid);
    }

    std::cout << "[OK]: Arrival Time del PID " << pid << " ('" << pcb.name 
              << "') actualizado de " << old_time << " a " << new_time << " ticks.\n";
              
    // 7. Liberar sección crítica
    pthread_mutex_unlock(&g_system.mutex);
}

static void cmd_load(const std::vector<std::string>& tokens) {
    if (tokens.size() != 2) {
        std::cout << "[ERROR DE SINTAXIS]: Cantidad de parámetros inválida.\n"
                  << "Uso correcto: load <archivo>\n";
        return;
    }
    std::string filepath = tokens[1];
    std::ifstream file(filepath);
    if (!file.is_open()) {
        std::cout << "[ERROR]: No se pudo abrir el archivo '" << filepath << "'. Verifique la ruta.\n";
        return;
    }

    std::string line;
    int line_num = 0;
    int loaded_count = 0;
    pthread_mutex_lock(&g_system.mutex);
    while (std::getline(file, line)) {
        ++line_num;
        std::string trimmed_line = line;
        trimString(trimmed_line);
        if (trimmed_line.empty() || trimmed_line[0] == '#') {
            continue; // Ignorar comentarios y líneas vacías
        }

        std::stringstream ss(trimmed_line);
        std::string name, burst_s, prio_s, arr_s, tam_s;
        if (!std::getline(ss, name, ',') ||
            !std::getline(ss, burst_s, ',') ||
            !std::getline(ss, prio_s, ',') ||
            !std::getline(ss, arr_s, ',') ||
            !std::getline(ss, tam_s)) {
            std::cout << "[ADVERTENCIA]: Línea " << line_num
                      << " malformada (se esperan 5 columnas: NOMBRE, BURST, PRIO, ARRIVAL, TAM_KB). Se omite.\n";
            continue;
        }
        if (tam_s.find(',') != std::string::npos) {
            std::cout << "[ADVERTENCIA]: Línea " << line_num
                      << " malformada (demasiadas columnas). Se omite.\n";
            continue;
        }

        trimString(name);
        trimString(burst_s);
        trimString(prio_s);
        trimString(arr_s);
        trimString(tam_s);

        int burst = 0, prio = 0, arr = 0, tam_kb = 0;
        if (name.empty() ||
            !parseIntStrict(burst_s, burst) || burst <= 0 ||
            !parseIntStrict(prio_s, prio) || prio < 1 || prio > 5 ||
            !parseIntStrict(arr_s, arr) || arr < 0 ||
            !parseIntStrict(tam_s, tam_kb) || tam_kb <= 0) {
            std::cout << "[ADVERTENCIA]: Línea " << line_num
                      << " malformada o con valores fuera de rango. Se omite.\n";
            continue;
        }

        PCB pcb;
        pcb.pid = g_system.next_pid++;
        pcb.name = name;
        pcb.initial_burst = burst;
        pcb.remaining_burst = burst;
        pcb.priority = prio;
        pcb.arrival_time = arr;

        if (pcb.arrival_time <= g_system.clock_ticks) {
            pcb.state = ProcessState::READY;
            g_system.ready_queue.push_back(pcb.pid);
        } else {
            pcb.state = ProcessState::NEW;
        }

        g_system.process_table[pcb.pid] = pcb;
        g_system.mmu.registerProcess(pcb.pid, pcb.name, burst, tam_kb);
        loaded_count++;
    }
    file.close();
    std::cout << "[OK]: Se cargaron " << loaded_count << " procesos desde '" << filepath << "'.\n";
    pthread_mutex_unlock(&g_system.mutex);
}

static void cmd_ps() {
    pthread_mutex_lock(&g_system.mutex);
    std::cout << "----------------------------------------------------------------------\n";
    std::cout << std::left << std::setw(8)  << "PID" 
              << std::setw(16) << "NOMBRE" 
              << std::setw(14) << "ESTADO" 
              << std::setw(18) << "BURST RESTANTE" 
              << std::setw(10) << "PRIORIDAD" << "\n";
    std::cout << "----------------------------------------------------------------------\n";

    for (const auto& pair : g_system.process_table) {
        const auto& pcb = pair.second;
        std::string burst_str = std::to_string(pcb.remaining_burst) + " ticks";
        std::cout << std::left << std::setw(8)  << pcb.pid 
                  << std::setw(16) << pcb.name 
                  << std::setw(14) << stateToString(pcb.state) 
                  << std::setw(18) << burst_str 
                  << std::setw(10) << pcb.priority << "\n";
    }
    std::cout << "----------------------------------------------------------------------\n";
    pthread_mutex_unlock(&g_system.mutex);
}

static void cmd_pcb(const std::vector<std::string>& tokens) {
    if (tokens.size() != 2) {
        std::cout << "[ERROR DE SINTAXIS]: Debe especificar el PID. Uso: pcb <PID>\n";
        return;
    }
    int pid = 0;
    if (!parseIntStrict(tokens[1], pid)) {
        std::cout << "[ERROR DE TIPO]: El PID debe ser un número entero positivo.\n";
        return;
    }

    pthread_mutex_lock(&g_system.mutex);
    if (g_system.process_table.find(pid) == g_system.process_table.end()) {
        std::cout << "[ERROR]: El PID " << pid << " no existe en el sistema.\n";
        pthread_mutex_unlock(&g_system.mutex);
        return;
    }

    const auto& pcb = g_system.process_table[pid];
    std::cout << "==================================================\n";
    std::cout << "CONTROL BLOCK DE PROCESO (PCB) - PID: " << pcb.pid << "\n";
    std::cout << "==================================================\n";
    std::cout << "Nombre del Proceso : " << pcb.name << "\n";
    std::cout << "Estado Actual      : " << stateToString(pcb.state) << "\n";
    std::cout << "Prioridad          : " << pcb.priority << "\n";
    std::cout << "Tiempo de Llegada  : " << pcb.arrival_time << " ticks\n";
    std::cout << "Ráfaga Inicial     : " << pcb.initial_burst << " ticks\n";
    std::cout << "Ráfaga Restante    : " << pcb.remaining_burst << " ticks\n";
    std::cout << "Tiempo de Espera   : " << pcb.waiting_time << " ticks\n";
    
    if (pcb.state == ProcessState::TERMINATED) {
        std::cout << "Tiempo de Retorno  : " << pcb.turnaround_time << " ticks\n";
    } else {
        std::cout << "Tiempo de Retorno  : N/A (En ejecución/pendiente)\n";
    }

    if (pcb.response_time != -1) {
        std::cout << "Tiempo de Respuesta: " << pcb.response_time << " ticks\n";
    } else {
        std::cout << "Tiempo de Respuesta: N/A (No ha iniciado)\n";
    }
    std::cout << "==================================================\n";
    pthread_mutex_unlock(&g_system.mutex);
}

static void cmd_set_sched(const std::vector<std::string>& tokens) {
    if (tokens.size() < 2 || tokens.size() > 3) {
        std::cout << "[ERROR DE SINTAXIS]: Uso correcto: set_sched <RR|SRTF> [quantum]\n";
        return;
    }
    std::string algo_str = tokens[1];
    if (algo_str != "RR" && algo_str != "SRTF") {
        std::cout << "[ERROR DE PARAMETRO]: Algoritmo no reconocido. Algoritmos válidos: RR, SRTF.\n";
        return;
    }

    int quantum = 2;
    if (tokens.size() == 3) {
        if (!parseIntStrict(tokens[2], quantum)) {
            std::cout << "[ERROR DE TIPO]: El quantum debe ser un entero positivo.\n";
            return;
        }
        if (quantum <= 0) {
            std::cout << "[ERROR DE RANGO]: El quantum debe ser mayor a 0.\n";
            return;
        }
    }

    pthread_mutex_lock(&g_system.mutex);
    if (algo_str == "RR") {
        g_system.active_algorithm = SchedAlgorithm::RR;
        g_system.quantum = quantum;
        std::cout << "[OK]: Algoritmo cambiado a Round Robin (Quantum = " << quantum << ").\n";
    } else {
        g_system.active_algorithm = SchedAlgorithm::SRTF;
        std::cout << "[OK]: Algoritmo cambiado a Shortest Remaining Time First (SRTF).\n";
    }
    pthread_mutex_unlock(&g_system.mutex);
}

static void cmd_set_speed(const std::vector<std::string>& tokens) {
    int speed = 0;
    if (tokens.size() != 2 || !parseIntStrict(tokens[1], speed)) {
        std::cout << "[ERROR DE SINTAXIS]: Uso correcto: set_speed <ms_por_tick>\n";
        return;
    }
    if (speed < 50 || speed > 5000) {
        std::cout << "[ERROR DE RANGO]: La velocidad debe estar entre 50 ms y 5000 ms.\n";
        return;
    }
    pthread_mutex_lock(&g_system.mutex);
    g_system.speed_ms = speed;
    std::cout << "[OK]: Velocidad del reloj simulado ajustada a " << speed << " ms por tick.\n";
    pthread_mutex_unlock(&g_system.mutex);
}

static void cmd_set_repl(const std::vector<std::string>& tokens) {
    if (tokens.size() != 2) {
        std::cout << "[ERROR DE SINTAXIS]: Uso correcto: set_repl <FIFO|LRU>\n";
        return;
    }

    const std::string& pol_str = tokens[1];
    if (pol_str != "FIFO" && pol_str != "LRU") {
        std::cout << "[ERROR DE PARAMETRO]: Política no reconocida. Políticas válidas: FIFO, LRU.\n";
        return;
    }

    pthread_mutex_lock(&g_system.mutex);
    if (pol_str == "FIFO") {
        g_system.mmu.setPolicy(ReplacementPolicy::FIFO);
        std::cout << "[OK]: Política de reemplazo cambiada a FIFO.\n";
    } else {
        g_system.mmu.setPolicy(ReplacementPolicy::LRU);
        std::cout << "[OK]: Política de reemplazo cambiada a LRU.\n";
    }
    pthread_mutex_unlock(&g_system.mutex);
}

static std::string formatFrameCell(int frame_idx, const Frame& frame) {
    std::ostringstream oss;
    oss << "Marco " << std::setw(2) << std::setfill('0') << frame_idx << ": ";
    if (frame.is_free) {
        oss << "[FREE]";
    } else {
        oss << "[PID " << frame.pid << " Pág " << frame.page_number << "]";
    }
    return oss.str();
}

static void cmd_mem() {
    pthread_mutex_lock(&g_system.mutex);
    auto ram = g_system.mmu.getRamSnapshot();
    std::string policy_str = (g_system.mmu.getPolicy() == ReplacementPolicy::FIFO) ? "FIFO" : "LRU";

    int occupied = 0;
    for (const auto& f : ram) {
        if (!f.is_free) {
            ++occupied;
        }
    }
    double pct = (static_cast<double>(occupied) / NUM_FRAMES) * 100.0;

    std::cout << "======================================================================\n";
    std::cout << "           MAPA DE MEMORIA FÍSICA (64 KB | 8 Marcos de 8 KB)          \n";
    std::cout << "======================================================================\n";
    for (int i = 0; i < NUM_FRAMES / 2; ++i) {
        std::string left_col = formatFrameCell(i, ram[static_cast<size_t>(i)]);
        std::string right_col = formatFrameCell(i + 4, ram[static_cast<size_t>(i + 4)]);
        std::cout << "  " << padVisualRight(left_col, 32) << " |  " << right_col << "\n";
    }
    std::cout << "----------------------------------------------------------------------\n";
    std::ios::fmtflags prev_flags = std::cout.flags();
    std::streamsize prev_prec = std::cout.precision();
    std::cout << std::fixed << std::setprecision(2);
    std::cout << "Marcos Ocupados: " << occupied << " / " << NUM_FRAMES
              << " (" << pct << "%) | Política Activa: " << policy_str
              << " | Conjunto Residente: " << MAX_RESIDENT_FRAMES << " marcos\n";
    std::cout.flags(prev_flags);
    std::cout.precision(prev_prec);
    std::cout << "======================================================================\n";
    pthread_mutex_unlock(&g_system.mutex);
}

static void cmd_pagetable(const std::vector<std::string>& tokens) {
    if (tokens.size() != 2) {
        std::cout << "[ERROR DE SINTAXIS]: Debe especificar el PID. Uso: pagetable <PID>\n";
        return;
    }

    int pid = 0;
    if (!parseIntStrict(tokens[1], pid) || pid <= 0) {
        std::cout << "[ERROR DE TIPO]: El PID debe ser un número entero positivo.\n";
        return;
    }

    pthread_mutex_lock(&g_system.mutex);
    if (g_system.process_table.find(pid) == g_system.process_table.end() ||
        !g_system.mmu.hasProcess(pid)) {
        std::cout << "[ERROR]: El PID " << pid << " no existe en el sistema.\n";
        pthread_mutex_unlock(&g_system.mutex);
        return;
    }

    PageTable pt = g_system.mmu.getPageTable(pid);
    std::cout << "======================================================================\n";
    std::cout << "TABLA DE PÁGINAS - PID " << pt.pid << " (" << pt.process_name << ")\n";
    std::cout << "======================================================================\n";
    std::cout << "Tamaño: " << pt.size_kb << " KB | Total de Páginas: " << pt.total_pages
              << " | Marcos Residentes: " << pt.resident_frames << "/" << MAX_RESIDENT_FRAMES << "\n";
    std::cout << "Secuencia de Referencias: [";
    for (size_t i = 0; i < pt.ref_string.size(); ++i) {
        std::cout << pt.ref_string[i];
        if (i + 1 < pt.ref_string.size()) {
            std::cout << ", ";
        }
    }
    std::cout << "]\n";
    std::cout << "----------------------------------------------------------------------\n";
    std::cout << padVisualRight("Pág Lógica", 14)
              << padVisualRight("Marco Físico", 16)
              << padVisualRight("Presencia (P)", 16)
              << "Info\n";
    std::cout << "----------------------------------------------------------------------\n";

    for (int page = 0; page < pt.total_pages; ++page) {
        const auto& entry = pt.entries[static_cast<size_t>(page)];
        std::string frame_str = (entry.present && entry.frame_number >= 0)
                                    ? std::to_string(entry.frame_number)
                                    : "-";
        std::string present_str = entry.present ? "1" : "0";
        std::string info_str = entry.present
                                   ? ("Tick carga: " + std::to_string(entry.load_tick) +
                                      " | Últ. uso: " + std::to_string(entry.last_used_tick))
                                   : "No cargada";

        std::cout << padVisualRight(std::to_string(page), 14)
                  << padVisualRight(frame_str, 16)
                  << padVisualRight(present_str, 16)
                  << info_str << "\n";
    }
    std::cout << "======================================================================\n";
    pthread_mutex_unlock(&g_system.mutex);
}

static void cmd_pagefaults() {
    pthread_mutex_lock(&g_system.mutex);
    auto events = g_system.mmu.getEventLog();
    int hits = g_system.mmu.total_hits;
    int faults = g_system.mmu.total_faults;
    int replacements = g_system.mmu.total_replacements;
    int total_refs = hits + faults;

    std::cout << "======================================================================\n";
    std::cout << "                HISTORIAL DE FALLOS DE PÁGINA (MMU)                   \n";
    std::cout << "======================================================================\n";
    if (events.empty()) {
        std::cout << "(Sin referencias de memoria registradas todavía.)\n";
    } else {
        for (const auto& ev : events) {
            std::cout << "[Tick " << ev.tick << "] PID " << ev.pid
                      << " (" << ev.process_name << ") -> Ref Pág " << ev.requested_page << " : ";
            if (ev.is_hit) {
                std::cout << "PAGE HIT -> En Marco " << ev.frame_number << "\n";
            } else if (!ev.is_replacement) {
                std::cout << "PAGE FAULT -> Asignado Marco " << ev.frame_number << "\n";
            } else {
                std::string ev_policy_str = (ev.policy == ReplacementPolicy::LRU) ? "LRU" : "FIFO";
                std::string info_label = (ev.policy == ReplacementPolicy::LRU) ? "Últ. uso: " : "Tick carga: ";
                std::cout << "PAGE FAULT (Cuota llena) -> REEMPLAZO " << ev_policy_str
                          << ": Sale Pág " << ev.victim_page;
                if (ev.victim_pid != -1 && ev.victim_pid != ev.pid) {
                    std::cout << " (de PID " << ev.victim_pid << ")";
                }
                std::cout << " (Marco " << ev.frame_number << ", " << info_label
                          << ev.victim_info_tick << "), Entra Pág " << ev.requested_page << "\n";
            }
        }
    }

    double hit_pct = (total_refs > 0) ? (static_cast<double>(hits) / total_refs) * 100.0 : 0.0;
    double fault_pct = (total_refs > 0) ? (static_cast<double>(faults) / total_refs) * 100.0 : 0.0;

    std::ios::fmtflags prev_flags = std::cout.flags();
    std::streamsize prev_prec = std::cout.precision();
    std::cout << std::fixed << std::setprecision(2);
    std::cout << "----------------------------------------------------------------------\n";
    std::cout << "Total Referencias : " << total_refs << "\n";
    std::cout << "Page Hits         : " << hits << " (" << hit_pct << "%)\n";
    std::cout << "Page Faults       : " << faults << " (" << fault_pct << "%)\n";
    std::cout << "Total Reemplazos  : " << replacements << "\n";
    std::cout << "======================================================================\n";
    std::cout.flags(prev_flags);
    std::cout.precision(prev_prec);
    pthread_mutex_unlock(&g_system.mutex);
}

static void cmd_gantt() {
    pthread_mutex_lock(&g_system.mutex);
    std::cout << "DIAGRAMA DE GANTT (0 - " << g_system.clock_ticks << " ticks):\n";
    for (size_t i = 0; i < g_system.gantt_history.size(); ++i) {
        const auto& entry = g_system.gantt_history[i];
        std::cout << "[" << entry.start_tick << "-" << entry.end_tick << ": " << entry.process_name << "]";
        if (i + 1 < g_system.gantt_history.size()) std::cout << " -> ";
    }
    std::cout << "\n";
    pthread_mutex_unlock(&g_system.mutex);
}

static void cmd_stats() {
    pthread_mutex_lock(&g_system.mutex);
    int total_processes = g_system.process_table.size();
    int terminated_count = 0;
    double sum_wt = 0.0, sum_tat = 0.0, sum_rt = 0.0;
    int rt_count = 0;

    for (const auto& pair : g_system.process_table) {
        const auto& pcb = pair.second;
        if (pcb.state == ProcessState::TERMINATED) {
            terminated_count++;
            sum_wt += pcb.waiting_time;
            sum_tat += pcb.turnaround_time;
        }
        if (pcb.response_time != -1) {
            sum_rt += pcb.response_time;
            rt_count++;
        }
    }

    double avg_wt = (terminated_count > 0) ? (sum_wt / terminated_count) : 0.0;
    double avg_tat = (terminated_count > 0) ? (sum_tat / terminated_count) : 0.0;
    double avg_rt = (rt_count > 0) ? (sum_rt / rt_count) : 0.0;

    double cpu_usage = 0.0;
    if (g_system.clock_ticks > 0) {
        cpu_usage = ((double)(g_system.clock_ticks - g_system.total_idle_ticks) / g_system.clock_ticks) * 100.0;
    }

    std::ios::fmtflags prev_flags = std::cout.flags();
    std::streamsize prev_prec = std::cout.precision();
    std::cout << "ESTADÍSTICAS DEL SISTEMA:\n";
    std::cout << "- Procesos Finalizados     : " << terminated_count << " / " << total_processes << "\n";
    std::cout << std::fixed << std::setprecision(2);
    std::cout << "- Tiempo Promedio de Espera : " << avg_wt << " ticks\n";
    std::cout << "- Tiempo Promedio de Retorno: " << avg_tat << " ticks\n";
    std::cout << "- Tiempo Promedio Respuesta : " << avg_rt << " ticks\n";
    std::cout << "- Uso de CPU               : " << cpu_usage << "%\n";

    int mmu_hits = g_system.mmu.total_hits;
    int mmu_faults = g_system.mmu.total_faults;
    int mmu_replacements = g_system.mmu.total_replacements;
    int mmu_total = mmu_hits + mmu_faults;
    double hit_rate = (mmu_total > 0) ? (static_cast<double>(mmu_hits) / mmu_total) * 100.0 : 0.0;
    std::cout << "- Tasa de Page Hits (MMU)  : " << hit_rate << "% (Hits: " << mmu_hits
              << ", Faults: " << mmu_faults << ", Reemplazos: " << mmu_replacements << ")\n";
    std::cout.flags(prev_flags);
    std::cout.precision(prev_prec);
    pthread_mutex_unlock(&g_system.mutex);
}

static void cmd_help() {
    std::cout << "======================================================================\n";
    std::cout << "                     MANUAL DE USUARIO - CLI SHELL                    \n";
    std::cout << "======================================================================\n";
    std::cout << "  create <nombre> <burst> <tam_kb> [prio] : Crea un proceso con memoria\n";
    std::cout << "  edit <PID> arrival <tick>               : Modifica el Arrival Time\n";
    std::cout << "  load <archivo>                          : Carga procesos desde CSV\n";
    std::cout << "  ps                                      : Muestra tabla de procesos\n";
    std::cout << "  pcb <PID>                               : Detalle del PCB de un PID\n";
    std::cout << "  set_sched <RR|SRTF> [q]                 : Algoritmo de CPU (RR/SRTF)\n";
    std::cout << "  set_repl <FIFO|LRU>                     : Política reemplazo páginas\n";
    std::cout << "  set_speed <ms>                          : Cambia velocidad del reloj\n";
    std::cout << "  start                                   : Inicia/Reanuda el motor\n";
    std::cout << "  pause                                   : Pausa el motor\n";
    std::cout << "  mem                                     : Mapa de los 8 marcos RAM\n";
    std::cout << "  pagetable <PID>                         : Tabla de páginas de un PID\n";
    std::cout << "  pagefaults                              : Historial de hits y fallos\n";
    std::cout << "  gantt                                   : Diagrama de Gantt acumulado\n";
    std::cout << "  stats                                   : Estadísticas CPU y MMU\n";
    std::cout << "  help                                    : Muestra este menú de ayuda\n";
    std::cout << "  exit                                    : Finaliza y libera memoria\n";
    std::cout << "======================================================================\n";
}

void* cli_thread(void* arg) {
    (void)arg;
    std::string line;

    std::cout << "UCAB - Simulador de Kernel, Procesos & Memoria Virtual (Fase II)\n";
    std::cout << "Escriba 'help' para ver los comandos disponibles.\n\n";

    while (true) {
        std::cout << "KernelSim> ";
        if (!std::getline(std::cin, line)) {
            pthread_mutex_lock(&g_system.mutex);
            g_system.is_system_active = false;
            pthread_mutex_unlock(&g_system.mutex);
            break;
        }

        std::stringstream ss(line);
        std::string token;
        std::vector<std::string> tokens;
        while (ss >> token) tokens.push_back(token);

        if (tokens.empty()) continue;

        std::string cmd = tokens[0];

        if (cmd == "exit") {
            pthread_mutex_lock(&g_system.mutex);
            g_system.is_system_active = false;
            pthread_mutex_unlock(&g_system.mutex);
            std::cout << "[SISTEMA]: Finalizando simulador...\n";
            break;
        } else if (cmd == "create") {
            cmd_create(tokens);
        } else if (cmd == "edit") {
            cmd_edit(tokens);
        } else if (cmd == "load") {
            cmd_load(tokens);
        } else if (cmd == "ps") {
            cmd_ps();
        } else if (cmd == "pcb") {
            cmd_pcb(tokens);
        } else if (cmd == "set_sched") {
            cmd_set_sched(tokens);
        } else if (cmd == "set_repl") {
            cmd_set_repl(tokens);
        } else if (cmd == "set_speed") {
            cmd_set_speed(tokens);
        } else if (cmd == "start") {
            pthread_mutex_lock(&g_system.mutex);
            g_system.is_engine_running = true;
            std::cout << "[OK]: Motor de Scheduling INICIADO.\n";
            pthread_mutex_unlock(&g_system.mutex);
        } else if (cmd == "pause") {
            pthread_mutex_lock(&g_system.mutex);
            g_system.is_engine_running = false;
            std::cout << "[OK]: Motor de Scheduling PAUSADO.\n";
            pthread_mutex_unlock(&g_system.mutex);
        } else if (cmd == "mem") {
            cmd_mem();
        } else if (cmd == "pagetable") {
            cmd_pagetable(tokens);
        } else if (cmd == "pagefaults") {
            cmd_pagefaults();
        } else if (cmd == "gantt") {
            cmd_gantt();
        } else if (cmd == "stats") {
            cmd_stats();
        } else if (cmd == "help") {
            cmd_help();
        } else {
            std::cout << "[ERROR DE SINTAXIS]: Comando '" << cmd << "' no reconocido. Escriba 'help'.\n";
        }
    }
    return nullptr;
}
