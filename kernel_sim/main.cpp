#include "system_state.h"
#include "scheduler.h"
#include "cli.h"
#include <iostream>
#include <pthread.h>

// Definición de la instancia global compartida
SystemState g_system;

int main() {
    pthread_t thread_cli, thread_cpu;

    // Crear el hilo del motor de CPU
    if (pthread_create(&thread_cpu, nullptr, cpu_scheduler_thread, nullptr) != 0) {
        std::cerr << "[FATAL]: Error al crear el Hilo Motor de CPU.\n";
        return 1;
    }

    // Crear el hilo de la Shell CLI
    if (pthread_create(&thread_cli, nullptr, cli_thread, nullptr) != 0) {
        std::cerr << "[FATAL]: Error al crear el Hilo CLI.\n";
        return 1;
    }

    // Esperar a que el usuario introduzca 'exit' en la CLI
    pthread_join(thread_cli, nullptr);
    pthread_join(thread_cpu, nullptr);

    std::cout << "[SISTEMA]: Simulación finalizada exitosamente.\n";
    return 0;
}
