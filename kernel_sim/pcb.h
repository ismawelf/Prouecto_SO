#ifndef PCB_H
#define PCB_H

#include <string>

// Estados posibles dentro del ciclo de vida del proceso
enum class ProcessState {
    NEW,
    READY,
    RUNNING,
    PAUSED,
    TERMINATED
};

// Algoritmos de planificación soportados
enum class SchedAlgorithm {
    RR,    // Round Robin
    SRTF   // Shortest Remaining Time First
};

// Estructura del Bloque de Control de Proceso (PCB)
struct PCB {
    int pid;                   // Identificador único de proceso
    std::string name;          // Nombre del proceso (sin espacios)
    ProcessState state;        // Estado actual del proceso
    int priority;              // Prioridad (1 a 5, por defecto 3)
    
    // Métricas de tiempo (expresadas en clock ticks)
    int arrival_time;          // Instante simulado de llegada
    int initial_burst;        // Ráfaga total requerida de CPU
    int remaining_burst;      // Ráfaga restante por ejecutar
    
    int start_time;            // Tick en el que ejecutó por primera vez (-1 si no ha ejecutado)
    int completion_time;       // Tick en el que finalizó su ejecución
    int waiting_time;          // Tiempo total acumulado en espera (W)
    int turnaround_time;       // Tiempo total de retorno (TAT = W + InitialBurst)
    int response_time;         // Tiempo de respuesta (RT = StartTime - ArrivalTime)

    PCB() 
        : pid(0), name(""), state(ProcessState::NEW), priority(3),
          arrival_time(0), initial_burst(0), remaining_burst(0),
          start_time(-1), completion_time(0), waiting_time(0),
          turnaround_time(0), response_time(-1) {}
};

// Estructura para registrar intervalos en el Diagrama de Gantt
struct GanttEntry {
    int start_tick;
    int end_tick;
    int pid;
    std::string process_name;
};

// Conversores auxiliares a cadena
inline std::string stateToString(ProcessState state) {
    switch (state) {
        case ProcessState::NEW:        return "NEW";
        case ProcessState::READY:      return "READY";
        case ProcessState::RUNNING:    return "RUNNING";
        case ProcessState::PAUSED:     return "PAUSED";
        case ProcessState::TERMINATED: return "TERMINATED";
        default:                       return "UNKNOWN";
    }
}

inline std::string schedToString(SchedAlgorithm algo) {
    switch (algo) {
        case SchedAlgorithm::RR:   return "RR";
        case SchedAlgorithm::SRTF: return "SRTF";
        default:                   return "UNKNOWN";
    }
}

#endif // PCB_H
