#ifndef SYSTEM_STATE_H
#define SYSTEM_STATE_H

#include "pcb.h"
#include "mmu.h"
#include <vector>
#include <deque>
#include <map>
#include <pthread.h>

struct SystemState {
    // Cerrojo Mutex y variable de condición POSIX para sincronización
    pthread_mutex_t mutex;
    pthread_cond_t main_cond;

    // Variables globales de tiempo y control del sistema
    int clock_ticks;                // Reloj discreto del sistema
    int speed_ms;                   // Retardo real por tick (defecto 1000 ms)
    bool is_engine_running;         // Control start / pause
    bool is_system_active;          // Control de cierre limpio (exit)

    // Control para ventana GUI opcional (ejecutada en el hilo principal)
    bool gui_requested;
    bool gui_running;

    // Configuración de planificación
    SchedAlgorithm active_algorithm;
    int quantum;                    // Cuanto para Round Robin (defecto 2)
    int current_quantum_used;       // Cuanto consumido por el proceso actual

    // Generador autoincremental de PIDs
    int next_pid;

    // Estructuras de datos de procesos (Planificador -> consulta únicamente PCB)
    std::map<int, PCB> process_table;     // Tabla completa de PCB por PID
    std::deque<int> ready_queue;           // Cola de PIDs en estado READY
    int running_pid;                       // PID del proceso en RUNNING (-1 si IDLE)

    // Subsistema de gestión de memoria desacoplado (MMU -> vinculado por PID)
    MemoryManager mmu;

    // Historial para el Diagrama de Gantt
    std::vector<GanttEntry> gantt_history;
    int total_idle_ticks;

    SystemState()
        : clock_ticks(0), speed_ms(1000), is_engine_running(false), is_system_active(true),
          gui_requested(false), gui_running(false),
          active_algorithm(SchedAlgorithm::RR), quantum(2), current_quantum_used(0),
          next_pid(1), running_pid(-1), total_idle_ticks(0) {
        pthread_mutex_init(&mutex, nullptr);
        pthread_cond_init(&main_cond, nullptr);
    }

    ~SystemState() {
        pthread_cond_destroy(&main_cond);
        pthread_mutex_destroy(&mutex);
    }
};

extern SystemState g_system;

#endif // SYSTEM_STATE_H
