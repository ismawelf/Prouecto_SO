#include "scheduler.h"
#include "system_state.h"
#include <iostream>
#include <unistd.h>
#include <algorithm>

// Función auxiliar (debe llamarse con el mutex ADQUIRIDO)
static void recordGantt(int pid, const std::string& name, int current_tick) {
    if (!g_system.gantt_history.empty()) {
        auto& last = g_system.gantt_history.back();
        if (last.pid == pid) {
            last.end_tick = current_tick;
            return;
        }
    }
    GanttEntry entry;
    entry.start_tick = current_tick - 1;
    entry.end_tick = current_tick;
    entry.pid = pid;
    entry.process_name = name;
    g_system.gantt_history.push_back(entry);
}

void* cpu_scheduler_thread(void* arg) {
    (void)arg;

    while (true) {
        pthread_mutex_lock(&g_system.mutex);
        
        if (!g_system.is_system_active) {
            pthread_mutex_unlock(&g_system.mutex);
            break;
        }

        if (!g_system.is_engine_running) {
            pthread_mutex_unlock(&g_system.mutex);
            usleep(100000); // 100ms de espera ociosa mientras está en pause
            continue;
        }

        int sleep_duration = g_system.speed_ms;

        // 1. Verificar si hay desapropiación o selección de nuevo proceso en RUNNING
        if (g_system.running_pid == -1) {
            if (!g_system.ready_queue.empty()) {
                if (g_system.active_algorithm == SchedAlgorithm::RR) {
                    g_system.running_pid = g_system.ready_queue.front();
                    g_system.ready_queue.pop_front();
                } else if (g_system.active_algorithm == SchedAlgorithm::SRTF) {
                    // Seleccionar el proceso con el menor burst restante
                    auto best_it = std::min_element(
                        g_system.ready_queue.begin(), g_system.ready_queue.end(),
                        [](int a, int b) {
                            return g_system.process_table[a].remaining_burst < g_system.process_table[b].remaining_burst;
                        }
                    );
                    g_system.running_pid = *best_it;
                    g_system.ready_queue.erase(best_it);
                }

                auto& pcb = g_system.process_table[g_system.running_pid];
                pcb.state = ProcessState::RUNNING;
                if (pcb.start_time == -1) {
                    pcb.start_time = g_system.clock_ticks;
                    pcb.response_time = pcb.start_time - pcb.arrival_time;
                }
                g_system.current_quantum_used = 0;
            }
        } else if (g_system.active_algorithm == SchedAlgorithm::SRTF && !g_system.ready_queue.empty()) {
            // Evaluación de desapropiación inmediata para SRTF
            int current_remaining = g_system.process_table[g_system.running_pid].remaining_burst;
            auto best_it = std::min_element(
                g_system.ready_queue.begin(), g_system.ready_queue.end(),
                [](int a, int b) {
                    return g_system.process_table[a].remaining_burst < g_system.process_table[b].remaining_burst;
                }
            );
            
            if (g_system.process_table[*best_it].remaining_burst < current_remaining) {
                // Desapropiar el proceso actual
                int old_pid = g_system.running_pid;
                g_system.process_table[old_pid].state = ProcessState::READY;
                g_system.ready_queue.push_back(old_pid);

                g_system.running_pid = *best_it;
                g_system.ready_queue.erase(best_it);
                
                auto& pcb = g_system.process_table[g_system.running_pid];
                pcb.state = ProcessState::RUNNING;
                if (pcb.start_time == -1) {
                    pcb.start_time = g_system.clock_ticks;
                    pcb.response_time = pcb.start_time - pcb.arrival_time;
                }
                g_system.current_quantum_used = 0;
            }
        }

        // 2. Simular consumo de ráfaga de CPU en el tick actual
        g_system.clock_ticks++;

        // Actualizar tiempos de espera para todos los procesos en READY
        for (int pid : g_system.ready_queue) {
            g_system.process_table[pid].waiting_time++;
        }

        if (g_system.running_pid != -1) {
            auto& pcb = g_system.process_table[g_system.running_pid];
            pcb.remaining_burst--;
            g_system.current_quantum_used++;

            recordGantt(pcb.pid, pcb.name, g_system.clock_ticks);

            // Verificar si el proceso terminó
            if (pcb.remaining_burst == 0) {
                pcb.state = ProcessState::TERMINATED;
                pcb.completion_time = g_system.clock_ticks;
                pcb.turnaround_time = pcb.completion_time - pcb.arrival_time;
                g_system.running_pid = -1;
                g_system.current_quantum_used = 0;
            } 
            // Verificar si expiró el quantum (solo en RR)
            else if (g_system.active_algorithm == SchedAlgorithm::RR &&
                     g_system.current_quantum_used >= g_system.quantum) {
                pcb.state = ProcessState::READY;
                g_system.ready_queue.push_back(pcb.pid);
                g_system.running_pid = -1;
                g_system.current_quantum_used = 0;
            }
        } else {
            g_system.total_idle_ticks++;
            recordGantt(-1, "IDLE", g_system.clock_ticks);
        }

        pthread_mutex_unlock(&g_system.mutex);

        // Retardo controlado fuera del mutex para permitir interacción continua de la CLI
        usleep(sleep_duration * 1000);
    }

    return nullptr;
}
