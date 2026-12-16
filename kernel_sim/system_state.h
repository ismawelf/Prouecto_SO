#ifndef SYSTEM_STATE_H
#define SYSTEM_STATE_H

#include "pcb.h"
#include "mmu.h"
#include <vector>
#include <deque>
#include <map>
#include <pthread.h>

struct SystemState {
    // Cerrojo Mutex POSIX obligatorio para la sincronización entre CLI y Motor
    pthread_mutex_t mutex;

    // Variables globales de tiempo y control del sistema
    int clock_ticks;                // Reloj discreto del sistema
    int speed_ms;                   // Retardo real por tick (defecto 1000 ms)
    bool is_engine_running;         // Control start / pause
    bool is_system_active;          // Control de cierre limpio (exit)

    // Configuración de planificación
    SchedAlgorithm active_algorithm;
    int quantum;                    // Cuanto para Round Robin (defecto 2)
    int current_quantum_used;       // Cuanto consumido por el proceso actual

    // Generador autoincremental de PIDs
    int next_pid;

    // Estructuras de datos de procesos
    std::map<int, PCB> process_table;     // Tabla completa de PCB por PID
    std::deque<int> ready_queue;           // Cola de PIDs en estado READY
    int running_pid;                       // PID del proceso en RUNNING (-1 si IDLE)
    
    // Historial para el Diagrama de Gantt
    std::vector<GanttEntry> gantt_history;
    int total_idle_ticks;

    // MMU desacoplada: paginación bajo demanda y reemplazo local.
    MemoryManager mmu;

    SystemState() 
        : clock_ticks(0), speed_ms(1000), is_engine_running(false), is_system_active(true),
          active_algorithm(SchedAlgorithm::RR), quantum(2), current_quantum_used(0),
          next_pid(1), running_pid(-1), total_idle_ticks(0) {
        pthread_mutex_init(&mutex, nullptr);
    }

    ~SystemState() {
        pthread_mutex_destroy(&mutex);
    }
};

extern SystemState g_system;

#endif // SYSTEM_STATE_H
