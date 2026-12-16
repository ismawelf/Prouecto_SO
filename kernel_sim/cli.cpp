#include "cli.h"
#include "system_state.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <vector>

// Helper seguro para validar y convertir un string a entero sin riesgo de crash por overflow
static bool parseIntStrict(const std::string& s, int& out) {
    if (s.empty()) return false;
    size_t start = (s[0] == '-') ? 1 : 0;
    if (start == 1 && s.length() == 1) return false;
    for (size_t i = start; i < s.length(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(s[i]))) return false;
    }
    try {
        size_t pos = 0;
        int val = std::stoi(s, &pos);
        if (pos != s.length()) return false;
        out = val;
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

static void trimString(std::string& s) {
    size_t p1 = s.find_first_not_of(" \t\r\n");
    if (p1 == std::string::npos) {
        s.clear();
        return;
    }
    size_t p2 = s.find_last_not_of(" \t\r\n");
    s = s.substr(p1, p2 - p1 + 1);
}

// ============================================================================
// Comandos de Gestión de Procesos y Memoria (Fase I + Fase II)
// ============================================================================

static void cmd_create(const std::vector<std::string>& tokens) {
    // Sintaxis Fase II: create <nombre> <burst> <tam_kb> [prio]
    if (tokens.size() < 4 || tokens.size() > 5) {
        std::cout << "[ERROR DE SINTAXIS]: Parámetros insuficientes o excesivos.\n"
                  << "Uso correcto: create <nombre> <burst> <tam_kb> [prio]\n";
        return;
    }

    std::string name = tokens[1];
    int burst = 0;
    if (!parseIntStrict(tokens[2], burst)) {
        std::cout << "[ERROR DE TIPO]: La ráfaga (burst) debe ser un entero mayor a 0.\n";
        return;
    }
    if (burst <= 0) {
        std::cout << "[ERROR DE RANGO]: La ráfaga (burst) debe ser un entero positivo mayor a 0.\n";
        return;
    }

    int tam_kb = 0;
    if (!parseIntStrict(tokens[3], tam_kb)) {
        std::cout << "[ERROR DE TIPO]: El tamaño en KB (tam_kb) debe ser un entero mayor a 0.\n";
        return;
    }
    if (tam_kb <= 0) {
        std::cout << "[ERROR DE RANGO]: El tamaño en KB (tam_kb) debe ser un entero positivo mayor a 0.\n";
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
    pcb.state = ProcessState::READY; // Llega en el tick actual -> entra directo a READY
    pcb.priority = priority;
    pcb.arrival_time = g_system.clock_ticks;
    pcb.initial_burst = burst;
    pcb.remaining_burst = burst;

    g_system.process_table[pcb.pid] = pcb;
    g_system.ready_queue.push_back(pcb.pid);

    // Registrar en la MMU de forma desacoplada (vinculado únicamente por PID)
    g_system.mmu.registerProcess(pcb.pid, pcb.name, tam_kb, burst);
    int total_pages = g_system.mmu.getPageTable(pcb.pid).total_pages;

    std::cout << "[OK]: Proceso '" << name << "' creado con PID " << pcb.pid
              << " (" << tam_kb << " KB -> " << total_pages << " páginas lógicas, "
              << burst << " ticks) e ingresado a READY en el tick " << pcb.arrival_time << ".\n";
    pthread_mutex_unlock(&g_system.mutex);
}

static void cmd_edit(const std::vector<std::string>& tokens) {
    if (tokens.size() != 4 || tokens[2] != "arrival") {
        std::cout << "[ERROR DE SINTAXIS]: Uso correcto: edit <PID> arrival <nuevo_tiempo>\n";
        return;
    }

    int pid = 0, new_time = 0;
    if (!parseIntStrict(tokens[1], pid) || !parseIntStrict(tokens[3], new_time)) {
        std::cout << "[ERROR DE TIPO]: El PID y el nuevo tiempo deben ser números enteros.\n";
        return;
    }

    if (pid <= 0) {
        std::cout << "[ERROR DE RANGO]: El PID debe ser un entero positivo.\n";
        return;
    }
    if (new_time < 0) {
        std::cout << "[ERROR DE RANGO]: El Arrival Time no puede ser negativo.\n";
        return;
    }

    pthread_mutex_lock(&g_system.mutex);

    auto it = g_system.process_table.find(pid);
    if (it == g_system.process_table.end()) {
        std::cout << "[ERROR]: El PID " << pid << " no existe en el sistema.\n";
        pthread_mutex_unlock(&g_system.mutex);
        return;
    }

    auto& pcb = it->second;
    if (pcb.start_time != -1 || pcb.state == ProcessState::TERMINATED) {
        std::cout << "[ERROR DE ESTADO]: No se puede editar el Arrival Time de un proceso que ya inició su ejecución.\n";
        pthread_mutex_unlock(&g_system.mutex);
        return;
    }

    int old_time = pcb.arrival_time;
    pcb.arrival_time = new_time;

    // Mantener consistencia entre estado NEW/READY y la cola ready_queue
    if (new_time > g_system.clock_ticks && pcb.state == ProcessState::READY) {
        pcb.state = ProcessState::NEW;
        auto q_it = std::find(g_system.ready_queue.begin(), g_system.ready_queue.end(), pid);
        if (q_it != g_system.ready_queue.end()) {
            g_system.ready_queue.erase(q_it);
        }
    } else if (new_time <= g_system.clock_ticks && pcb.state == ProcessState::NEW) {
        pcb.state = ProcessState::READY;
        g_system.ready_queue.push_back(pid);
    }

    std::cout << "[OK]: Arrival Time del PID " << pid << " ('" << pcb.name
              << "') actualizado de " << old_time << " a " << new_time << " ticks.\n";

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
    int skipped_count = 0;

    pthread_mutex_lock(&g_system.mutex);
    while (std::getline(file, line)) {
        line_num++;
        trimString(line);
        if (line.empty() || line[0] == '#') {
            continue;
        }

        // Formato Fase II (5 columnas): NOMBRE, BURST, PRIO, ARRIVAL, TAM_KB
        std::stringstream ss(line);
        std::string name, burst_s, prio_s, arr_s, tam_s, extra_s;
        if (!std::getline(ss, name, ',') || !std::getline(ss, burst_s, ',') ||
            !std::getline(ss, prio_s, ',') || !std::getline(ss, arr_s, ',') ||
            !std::getline(ss, tam_s, ',')) {
            std::cout << "[ADVERTENCIA]: Línea " << line_num
                      << " ignorada (se esperan 5 columnas: NOMBRE, BURST, PRIO, ARRIVAL, TAM_KB).\n";
            skipped_count++;
            continue;
        }
        if (std::getline(ss, extra_s, ',')) {
            std::cout << "[ADVERTENCIA]: Línea " << line_num
                      << " ignorada (demasiadas columnas).\n";
            skipped_count++;
            continue;
        }

        trimString(name);
        trimString(burst_s);
        trimString(prio_s);
        trimString(arr_s);
        trimString(tam_s);

        int burst = 0, prio = 0, arrival = 0, tam_kb = 0;
        bool has_space_in_name = (name.find(' ') != std::string::npos || name.find('\t') != std::string::npos);
        if (name.empty() || has_space_in_name ||
            !parseIntStrict(burst_s, burst) || !parseIntStrict(prio_s, prio) ||
            !parseIntStrict(arr_s, arrival) || !parseIntStrict(tam_s, tam_kb) ||
            burst <= 0 || prio < 1 || prio > 5 || arrival < 0 || tam_kb <= 0) {
            std::cout << "[ADVERTENCIA]: Línea " << line_num
                      << " ignorada por valores inválidos ('" << line << "').\n";
            skipped_count++;
            continue;
        }

        PCB pcb;
        pcb.pid = g_system.next_pid++;
        pcb.name = name;
        pcb.initial_burst = burst;
        pcb.remaining_burst = burst;
        pcb.priority = prio;
        pcb.arrival_time = arrival;

        if (arrival <= g_system.clock_ticks) {
            pcb.state = ProcessState::READY;
            g_system.ready_queue.push_back(pcb.pid);
        } else {
            pcb.state = ProcessState::NEW;
        }

        g_system.process_table[pcb.pid] = pcb;
        g_system.mmu.registerProcess(pcb.pid, pcb.name, tam_kb, burst);
        loaded_count++;
    }
    file.close();

    std::cout << "[OK]: Se cargaron " << loaded_count << " procesos desde '" << filepath << "'";
    if (skipped_count > 0) {
        std::cout << " (" << skipped_count << " líneas ignoradas por formato inválido)";
    }
    std::cout << ".\n";
    pthread_mutex_unlock(&g_system.mutex);
}

static void cmd_ps(const std::vector<std::string>& tokens) {
    if (tokens.size() != 1) {
        std::cout << "[ERROR DE SINTAXIS]: El comando 'ps' no acepta parámetros.\n";
        return;
    }
    pthread_mutex_lock(&g_system.mutex);
    std::cout << "Tick Actual: " << g_system.clock_ticks
              << " | Motor: " << (g_system.is_engine_running ? "EJECUTANDO" : "PAUSADO")
              << " | Sched: " << schedToString(g_system.active_algorithm)
              << " | MMU: " << policyToString(g_system.mmu.getPolicy()) << "\n";
    std::cout << "----------------------------------------------------------------------\n";
    std::cout << std::left << std::setw(8)  << "PID"
              << std::setw(16) << "NOMBRE"
              << std::setw(14) << "ESTADO"
              << std::setw(18) << "BURST RESTANTE"
              << std::setw(10) << "PRIORIDAD" << "\n";
    std::cout << "----------------------------------------------------------------------\n";

    for (const auto& pair : g_system.process_table) {
        const auto& pcb = pair.second;
        std::string burst_str = std::to_string(pcb.remaining_burst) + "s";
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
    if (!parseIntStrict(tokens[1], pid) || pid <= 0) {
        std::cout << "[ERROR DE TIPO]: El PID debe ser un número entero positivo.\n";
        return;
    }

    pthread_mutex_lock(&g_system.mutex);
    auto it = g_system.process_table.find(pid);
    if (it == g_system.process_table.end()) {
        std::cout << "[ERROR]: El PID " << pid << " no existe en el sistema.\n";
        pthread_mutex_unlock(&g_system.mutex);
        return;
    }

    const auto& pcb = it->second;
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

static void cmd_set_repl(const std::vector<std::string>& tokens) {
    if (tokens.size() != 2) {
        std::cout << "[ERROR DE SINTAXIS]: Uso correcto: set_repl <FIFO|LRU>\n";
        return;
    }
    const std::string& algo_str = tokens[1];
    if (algo_str != "FIFO" && algo_str != "LRU") {
        std::cout << "[ERROR DE PARAMETRO]: Política no reconocida. Debe ser exactamente FIFO o LRU.\n";
        return;
    }

    pthread_mutex_lock(&g_system.mutex);
    if (algo_str == "FIFO") {
        g_system.mmu.setPolicy(ReplacementPolicy::FIFO);
        std::cout << "[OK]: Política de reemplazo de páginas cambiada a FIFO (First-In, First-Out).\n";
    } else {
        g_system.mmu.setPolicy(ReplacementPolicy::LRU);
        std::cout << "[OK]: Política de reemplazo de páginas cambiada a LRU (Least Recently Used).\n";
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

static void cmd_mem(const std::vector<std::string>& tokens) {
    if (tokens.size() != 1) {
        std::cout << "[ERROR DE SINTAXIS]: El comando 'mem' no acepta parámetros.\n";
        return;
    }

    pthread_mutex_lock(&g_system.mutex);
    const auto& frames = g_system.mmu.getFrames();
    int used = g_system.mmu.getUsedFrameCount();
    double pct = (static_cast<double>(used) / NUM_FRAMES) * 100.0;

    auto formatFrame = [&](int idx) -> std::string {
        std::ostringstream oss;
        oss << "Marco " << std::setw(2) << std::setfill('0') << idx << " : ";
        if (frames[idx].is_free) {
            oss << "[FREE]";
        } else {
            oss << "[PID " << frames[idx].pid << " - Pág " << frames[idx].page_number << "]";
        }
        return oss.str();
    };

    std::cout << "==================================================\n";
    std::cout << "  MAPA DE MEMORIA PRINCIPAL (" << RAM_SIZE_KB << " KB / "
              << NUM_FRAMES << " Marcos de " << PAGE_SIZE_KB << " KB)\n";
    std::cout << "  Política de Reemplazo: " << policyToString(g_system.mmu.getPolicy())
              << " | Conjunto Residente: " << MAX_RESIDENT_FRAMES << " marcos\n";
    std::cout << "==================================================\n";

    int half = NUM_FRAMES / 2;
    for (int i = 0; i < half; ++i) {
        std::string left_col = formatFrame(i);
        std::string right_col = formatFrame(i + half);
        // En UTF-8 "Pág" tiene 1 byte extra por la tilde 'á'; compensamos para alineación visual exacta
        size_t visual_len = frames[i].is_free ? left_col.size() : (left_col.size() - 1);
        size_t target_width = 30;
        size_t pad = (visual_len < target_width) ? (target_width - visual_len) : 2;
        std::cout << left_col << std::string(pad, ' ') << right_col << "\n";
    }

    std::cout << "==================================================\n";
    std::cout << std::fixed << std::setprecision(2);
    std::cout << "Marcos Ocupados: " << used << " / " << NUM_FRAMES << " (" << pct << "%)\n";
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
    if (!g_system.mmu.hasPageTable(pid)) {
        std::cout << "[ERROR]: El PID " << pid << " no existe en la MMU.\n";
        pthread_mutex_unlock(&g_system.mutex);
        return;
    }

    const auto& pt = g_system.mmu.getPageTable(pid);
    ReplacementPolicy active_policy = g_system.mmu.getPolicy();

    std::cout << "==================================================\n";
    std::cout << "  TABLA DE PÁGINAS - Proceso: " << pt.process_name << " (PID: " << pt.pid << ")\n";
    std::cout << "  Tamaño: " << pt.size_kb << " KB | Total Páginas: " << pt.total_pages
              << " | Marcos: " << pt.resident_frames << "/" << MAX_RESIDENT_FRAMES << "\n";
    std::cout << "  Secuencia Generada (" << pt.ref_string.size() << " ticks): [";
    for (size_t i = 0; i < pt.ref_string.size(); ++i) {
        std::cout << pt.ref_string[i];
        if (i + 1 < pt.ref_string.size()) std::cout << ", ";
    }
    std::cout << "]\n";
    std::cout << "==================================================\n";
    std::cout << "Pág. Lógica | Marco Físico | Bit Presencia (P) | Info (Carga/Uso)\n";
    std::cout << "-----------------------------------------------------------------\n";

    for (int p = 0; p < pt.total_pages; ++p) {
        const auto& e = pt.entries[p];
        std::string frame_str = e.present ? std::to_string(e.frame_number) : "-";
        int bit_p = e.present ? 1 : 0;
        std::string info;
        if (!e.present) {
            info = "No cargada";
        } else if (active_policy == ReplacementPolicy::LRU) {
            info = "Tick carga: " + std::to_string(e.load_tick) +
                   " | Ult. uso: " + std::to_string(e.last_used_tick);
        } else {
            info = "Tick carga: " + std::to_string(e.load_tick);
        }

        std::cout << std::setfill(' ')
                  << std::setw(6) << std::right << p << "      | "
                  << std::setw(6) << std::right << frame_str << "       | "
                  << std::setw(9) << std::right << bit_p << "         | "
                  << info << "\n";
    }
    std::cout << "==================================================\n";
    pthread_mutex_unlock(&g_system.mutex);
}

static void cmd_pagefaults(const std::vector<std::string>& tokens) {
    if (tokens.size() != 1) {
        std::cout << "[ERROR DE SINTAXIS]: El comando 'pagefaults' no acepta parámetros.\n";
        return;
    }

    pthread_mutex_lock(&g_system.mutex);
    const auto& log = g_system.mmu.getEventLog();
    int total_refs = g_system.mmu.getTotalReferences();
    int hits = g_system.mmu.getPageHits();
    int faults = g_system.mmu.getPageFaults();
    int replacements = g_system.mmu.getTotalReplacements();

    std::cout << "HISTORIAL DE FALLOS DE PÁGINA Y REEMPLAZOS:\n";
    if (log.empty()) {
        std::cout << "  (Sin accesos a memoria registrados todavía)\n";
    } else {
        for (const auto& ev : log) {
            std::cout << "[Tick " << ev.tick << "] PID " << ev.pid
                      << " (" << ev.process_name << ") -> Ref Pág " << ev.requested_page << " : ";
            if (ev.is_hit) {
                std::cout << "PAGE HIT   -> En Marco " << ev.frame_number << "\n";
            } else if (!ev.is_replacement) {
                std::cout << "PAGE FAULT -> Asignado Marco " << ev.frame_number << "\n";
            } else {
                std::string reason = ev.is_global_fallback ? "RAM llena" : "Cuota llena";
                std::cout << "PAGE FAULT (" << reason << ") -> REEMPLAZO "
                          << policyToString(ev.policy) << ": Sale ";
                if (ev.is_global_fallback) {
                    std::cout << "PID " << ev.victim_pid << " ";
                }
                std::cout << "Pág " << ev.victim_page << " (Marco " << ev.frame_number;
                if (ev.policy == ReplacementPolicy::LRU) {
                    std::cout << ", Ult. uso: Tick " << ev.victim_metric_tick;
                } else {
                    std::cout << ", Carga: Tick " << ev.victim_metric_tick;
                }
                std::cout << "), Entra Pág " << ev.requested_page << "\n";
            }
        }
    }

    double hit_pct = (total_refs > 0) ? (static_cast<double>(hits) / total_refs) * 100.0 : 0.0;
    double fault_pct = (total_refs > 0) ? (static_cast<double>(faults) / total_refs) * 100.0 : 0.0;

    std::cout << "\nRESUMEN DE MEMORIA:\n";
    std::cout << std::fixed << std::setprecision(1);
    std::cout << "- Total Referencias : " << total_refs << "\n";
    std::cout << "- Page Hits         : " << hits << " (" << hit_pct << "%)\n";
    std::cout << "- Page Faults       : " << faults << " (" << fault_pct << "%)\n";
    std::cout << "- Total Reemplazos  : " << replacements << "\n";
    pthread_mutex_unlock(&g_system.mutex);
}

static void cmd_gui(const std::vector<std::string>& tokens) {
    if (tokens.size() != 1) {
        std::cout << "[ERROR DE SINTAXIS]: El comando 'gui' no acepta parámetros.\n";
        return;
    }

#ifdef ENABLE_GUI
    const char* display = std::getenv("DISPLAY");
    const char* wayland = std::getenv("WAYLAND_DISPLAY");
    if ((!display || display[0] == '\0') && (!wayland || wayland[0] == '\0')) {
        std::cout << "[ERROR]: No se detectó un entorno gráfico activo (DISPLAY / WAYLAND_DISPLAY).\n";
        return;
    }

    pthread_mutex_lock(&g_system.mutex);
    if (g_system.gui_running || g_system.gui_requested) {
        std::cout << "[INFO]: La ventana gráfica ya se encuentra abierta.\n";
        pthread_mutex_unlock(&g_system.mutex);
        return;
    }
    g_system.gui_requested = true;
    pthread_cond_signal(&g_system.main_cond);
    std::cout << "[OK]: Abriendo ventana gráfica interactiva de la MMU (Qt6)...\n";
    pthread_mutex_unlock(&g_system.mutex);
#else
    std::cout << "[INFO]: Este binario fue compilado sin soporte GUI (use 'make' con Qt6 instalado).\n";
#endif
}

static void cmd_gantt(const std::vector<std::string>& tokens) {
    if (tokens.size() != 1) {
        std::cout << "[ERROR DE SINTAXIS]: El comando 'gantt' no acepta parámetros.\n";
        return;
    }
    pthread_mutex_lock(&g_system.mutex);
    std::cout << "DIAGRAMA DE GANTT (0 - " << g_system.clock_ticks << " ticks):\n";
    if (g_system.gantt_history.empty()) {
        std::cout << "  (Sin ticks ejecutados todavía)\n";
    } else {
        for (size_t i = 0; i < g_system.gantt_history.size(); ++i) {
            const auto& entry = g_system.gantt_history[i];
            std::cout << "[" << entry.start_tick << "-" << entry.end_tick << "s: " << entry.process_name << "]";
            if (i + 1 < g_system.gantt_history.size()) std::cout << " -> ";
        }
        std::cout << "\n";
    }
    pthread_mutex_unlock(&g_system.mutex);
}

static void cmd_stats(const std::vector<std::string>& tokens) {
    if (tokens.size() != 1) {
        std::cout << "[ERROR DE SINTAXIS]: El comando 'stats' no acepta parámetros.\n";
        return;
    }
    pthread_mutex_lock(&g_system.mutex);
    int total_processes = static_cast<int>(g_system.process_table.size());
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
        cpu_usage = (static_cast<double>(g_system.clock_ticks - g_system.total_idle_ticks) / g_system.clock_ticks) * 100.0;
    }

    int total_refs = g_system.mmu.getTotalReferences();
    double hit_rate = (total_refs > 0)
                          ? (static_cast<double>(g_system.mmu.getPageHits()) / total_refs) * 100.0
                          : 0.0;

    std::cout << "ESTADÍSTICAS DEL SISTEMA (Tick " << g_system.clock_ticks << "):\n";
    std::cout << "- Procesos Finalizados      : " << terminated_count << " / " << total_processes << "\n";
    std::cout << std::fixed << std::setprecision(2);
    std::cout << "- Tiempo Promedio de Espera : " << avg_wt << " ticks\n";
    std::cout << "- Tiempo Promedio de Retorno: " << avg_tat << " ticks\n";
    std::cout << "- Tiempo Promedio Respuesta : " << avg_rt << " ticks\n";
    std::cout << "- Uso de CPU                : " << cpu_usage << "%\n";
    std::cout << "- Tasa de Page Hits (MMU)   : " << hit_rate << "% ("
              << g_system.mmu.getPageHits() << " hits / "
              << g_system.mmu.getPageFaults() << " faults / "
              << g_system.mmu.getTotalReplacements() << " reemplazos)\n";
    pthread_mutex_unlock(&g_system.mutex);
}

static void cmd_help() {
    std::cout << "=========================================================================\n";
    std::cout << "                  MANUAL DE USUARIO - CLI SHELL (FASE II)                \n";
    std::cout << "=========================================================================\n";
    std::cout << "  create <nombre> <burst> <tam_kb> [prio] : Crea proceso y su PageTable\n";
    std::cout << "  load <archivo>                          : Carga lote (5 columnas CSV)\n";
    std::cout << "  edit <PID> arrival <tick>               : Edita Arrival Time (pre-CPU)\n";
    std::cout << "  ps                                      : Muestra la tabla de procesos\n";
    std::cout << "  pcb <PID>                               : Detalle del PCB de un proceso\n";
    std::cout << "  set_sched <RR|SRTF> [quantum]           : Configura planificador CPU\n";
    std::cout << "  set_repl <FIFO|LRU>                     : Configura reemplazo de páginas\n";
    std::cout << "  set_speed <ms>                          : Velocidad del reloj (50-5000)\n";
    std::cout << "  start                                   : Inicia/Reanuda el motor\n";
    std::cout << "  pause                                   : Pausa el motor de ejecución\n";
    std::cout << "  mem                                     : Mapa físico de RAM (8 marcos)\n";
    std::cout << "  pagetable <PID>                         : Tabla de páginas y referencias\n";
    std::cout << "  pagefaults                              : Historial Hits/Faults/Reempl.\n";
    std::cout << "  gantt                                   : Diagrama de Gantt acumulado\n";
    std::cout << "  stats                                   : Estadísticas globales CPU/MMU\n";
    std::cout << "  gui                                     : Abre monitor gráfico (Qt6)\n";
    std::cout << "  help                                    : Muestra este menú de ayuda\n";
    std::cout << "  exit                                    : Finaliza el simulador\n";
    std::cout << "=========================================================================\n";
}

void* cli_thread(void* arg) {
    (void)arg;
    std::string line;

    std::cout << "=========================================================================\n";
    std::cout << " UCAB - Simulador de Kernel: CPU & Gestión de Memoria Paginada (Fase II)\n";
    std::cout << " RAM: " << RAM_SIZE_KB << " KB (" << NUM_FRAMES << " marcos de "
              << PAGE_SIZE_KB << " KB) | Conjunto Residente: " << MAX_RESIDENT_FRAMES
              << " | Reemplazo: FIFO\n";
    std::cout << " Escriba 'help' para ver los comandos disponibles.\n";
    std::cout << "=========================================================================\n\n";

    while (true) {
        std::cout << "KernelSim> " << std::flush;
        if (!std::getline(std::cin, line)) {
            pthread_mutex_lock(&g_system.mutex);
            g_system.is_system_active = false;
            pthread_cond_signal(&g_system.main_cond);
            pthread_mutex_unlock(&g_system.mutex);
            break;
        }

        std::stringstream ss(line);
        std::string token;
        std::vector<std::string> tokens;
        while (ss >> token) tokens.push_back(token);

        if (tokens.empty()) continue;

        const std::string& cmd = tokens[0];

        if (cmd == "exit") {
            pthread_mutex_lock(&g_system.mutex);
            g_system.is_system_active = false;
            pthread_cond_signal(&g_system.main_cond);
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
            cmd_ps(tokens);
        } else if (cmd == "pcb") {
            cmd_pcb(tokens);
        } else if (cmd == "set_sched") {
            cmd_set_sched(tokens);
        } else if (cmd == "set_repl") {
            cmd_set_repl(tokens);
        } else if (cmd == "set_speed") {
            cmd_set_speed(tokens);
        } else if (cmd == "start") {
            if (tokens.size() != 1) {
                std::cout << "[ERROR DE SINTAXIS]: El comando 'start' no acepta parámetros.\n";
                continue;
            }
            pthread_mutex_lock(&g_system.mutex);
            g_system.is_engine_running = true;
            std::cout << "[OK]: Motor de Scheduling & MMU INICIADO.\n";
            pthread_mutex_unlock(&g_system.mutex);
        } else if (cmd == "pause") {
            if (tokens.size() != 1) {
                std::cout << "[ERROR DE SINTAXIS]: El comando 'pause' no acepta parámetros.\n";
                continue;
            }
            pthread_mutex_lock(&g_system.mutex);
            g_system.is_engine_running = false;
            std::cout << "[OK]: Motor de Scheduling & MMU PAUSADO (Tick actual: "
                      << g_system.clock_ticks << ").\n";
            pthread_mutex_unlock(&g_system.mutex);
        } else if (cmd == "mem") {
            cmd_mem(tokens);
        } else if (cmd == "pagetable") {
            cmd_pagetable(tokens);
        } else if (cmd == "pagefaults") {
            cmd_pagefaults(tokens);
        } else if (cmd == "gui") {
            cmd_gui(tokens);
        } else if (cmd == "gantt") {
            cmd_gantt(tokens);
        } else if (cmd == "stats") {
            cmd_stats(tokens);
        } else if (cmd == "help") {
            cmd_help();
        } else {
            std::cout << "[ERROR DE SINTAXIS]: Comando '" << cmd << "' no reconocido. Escriba 'help'.\n";
        }
    }
    return nullptr;
}
