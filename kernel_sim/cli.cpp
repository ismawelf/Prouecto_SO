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
    if (tokens.size() < 3 || tokens.size() > 4) {
        std::cout << "[ERROR DE SINTAXIS]: Parámetros insuficientes o excesivos.\n"
                  << "Uso correcto: create <nombre> <burst_time> [prioridad]\n";
        return;
    }
    std::string name = tokens[1];
    int burst = 0;
    if (!parseIntStrict(tokens[2], burst)) {
        std::cout << "[ERROR DE TIPO]: La ráfaga debe ser un entero mayor a 0.\n";
        return;
    }
    if (burst <= 0) {
        std::cout << "[ERROR DE RANGO]: La ráfaga debe ser un entero positivo mayor a 0.\n";
        return;
    }
    int priority = 3;
    if (tokens.size() == 4) {
        if (!parseIntStrict(tokens[3], priority)) {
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

    // Si ya llegó (o clock==0), entra a READY; si arrival_time es futuro, permanece en NEW
    if (g_system.clock_ticks == 0 || pcb.arrival_time <= g_system.clock_ticks) {
        pcb.state = ProcessState::READY;
        g_system.ready_queue.push_back(pcb.pid);
        std::cout << "[OK]: Proceso '" << name << "' creado con PID " << pcb.pid
                  << " e ingresado a la cola de LISTOS en el tick " << pcb.arrival_time << ".\n";
    } else {
        pcb.state = ProcessState::NEW;
        std::cout << "[OK]: Proceso '" << name << "' creado con PID " << pcb.pid
                  << " en estado NEW (llegada en tick " << pcb.arrival_time << ").\n";
    }

    g_system.process_table[pcb.pid] = pcb;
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
    int loaded_count = 0;
    pthread_mutex_lock(&g_system.mutex);
    while (std::getline(file, line)) {
        if (line.empty() || line[0] == '#') continue; // Ignorar comentarios y líneas vacías
        std::stringstream ss(line);
        std::string name, burst_s, prio_s, arr_s;
        if (std::getline(ss, name, ',') && std::getline(ss, burst_s, ',') &&
            std::getline(ss, prio_s, ',') && std::getline(ss, arr_s, ',')) {
            
            auto trim = [](std::string& s) {
                size_t p1 = s.find_first_not_of(" \t\r\n");
                size_t p2 = s.find_last_not_of(" \t\r\n");
                s = (p1 == std::string::npos) ? "" : s.substr(p1, p2 - p1 + 1);
            };
            trim(name); trim(burst_s); trim(prio_s); trim(arr_s);

            int burst = 0, prio = 0, arr = 0;
            if (parseIntStrict(burst_s, burst) && parseIntStrict(prio_s, prio) && parseIntStrict(arr_s, arr)) {
                PCB pcb;
                pcb.pid = g_system.next_pid++;
                pcb.name = name;
                pcb.initial_burst = burst;
                pcb.remaining_burst = pcb.initial_burst;
                pcb.priority = prio;
                pcb.arrival_time = arr;

                if (pcb.arrival_time <= g_system.clock_ticks) {
                    pcb.state = ProcessState::READY;
                    g_system.ready_queue.push_back(pcb.pid);
                } else {
                    pcb.state = ProcessState::NEW;
                }

                g_system.process_table[pcb.pid] = pcb;
                loaded_count++;
            }
        }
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

    std::cout << "ESTADÍSTICAS DEL SISTEMA:\n";
    std::cout << "- Procesos Finalizados     : " << terminated_count << " / " << total_processes << "\n";
    std::cout << std::fixed << std::setprecision(2);
    std::cout << "- Tiempo Promedio de Espera : " << avg_wt << " ticks\n";
    std::cout << "- Tiempo Promedio de Retorno: " << avg_tat << " ticks\n";
    std::cout << "- Tiempo Promedio Respuesta : " << avg_rt << " ticks\n";
    std::cout << "- Uso de CPU               : " << cpu_usage << "%\n";
    pthread_mutex_unlock(&g_system.mutex);
}

static void cmd_help() {
    std::cout << "======================================================================\n";
    std::cout << "                     MANUAL DE USUARIO - CLI SHELL                    \n";
    std::cout << "======================================================================\n";
    std::cout << "  create <name> <burst> [prio] : Crea un nuevo proceso\n";
    std::cout << "  edit <PID> arrival <tick>    : Modifica el Arrival Time de un proceso\n";
    std::cout << "  load <archivo>               : Carga masiva de procesos por lote\n";
    std::cout << "  ps                           : Muestra la tabla de procesos\n";
    std::cout << "  pcb <PID>                    : Muestra el detalle del PCB de un proceso\n";
    std::cout << "  set_sched <RR|SRTF> [q]      : Establece el algoritmo (Round Robin / SRTF)\n";
    std::cout << "  set_speed <ms>               : Cambia la velocidad del reloj\n";
    std::cout << "  start                        : Inicia/Reanuda la ejecución del motor\n";
    std::cout << "  pause                        : Pausa la ejecución del motor\n";
    std::cout << "  gantt                        : Muestra el Diagrama de Gantt acumulado\n";
    std::cout << "  stats                        : Muestra las estadísticas globales del sistema\n";
    std::cout << "  help                         : Muestra este menú de ayuda\n";
    std::cout << "  exit                         : Finaliza la simulación y libera memoria\n";
    std::cout << "======================================================================\n";
}

void* cli_thread(void* arg) {
    (void)arg;
    std::string line;

    std::cout << "UCAB - Simulador de Kernel & Gestor de Procesos (Fase I)\n";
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
