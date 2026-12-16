#include "system_state.h"
#include "scheduler.h"
#include "cli.h"
#ifdef ENABLE_GUI
#include "gui.h"
#endif
#include <iostream>
#include <pthread.h>

// Definición de la instancia global compartida
SystemState g_system;

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    pthread_t thread_cli, thread_cpu;

    // Crear el Hilo Motor de CPU (planificación + acceso síncrono a la MMU)
    if (pthread_create(&thread_cpu, nullptr, cpu_scheduler_thread, nullptr) != 0) {
        std::cerr << "[FATAL]: Error al crear el Hilo Motor de CPU.\n";
        return 1;
    }

    // Crear el Hilo de la Shell CLI
    if (pthread_create(&thread_cli, nullptr, cli_thread, nullptr) != 0) {
        std::cerr << "[FATAL]: Error al crear el Hilo CLI.\n";
        return 1;
    }

#ifdef ENABLE_GUI
    // El hilo principal espera eventos de cierre o solicitudes del comando 'gui'
    // (Qt6 exige que QApplication y la ventana gráfica corran en el hilo principal)
    while (true) {
        pthread_mutex_lock(&g_system.mutex);
        while (g_system.is_system_active && !g_system.gui_requested) {
            pthread_cond_wait(&g_system.main_cond, &g_system.mutex);
        }

        bool should_exit = !g_system.is_system_active;
        bool launch_gui = g_system.gui_requested && g_system.is_system_active;
        if (launch_gui) {
            g_system.gui_requested = false;
            g_system.gui_running = true;
        }
        pthread_mutex_unlock(&g_system.mutex);

        if (should_exit) {
            break;
        }

        if (launch_gui) {
            run_memory_gui();
            pthread_mutex_lock(&g_system.mutex);
            g_system.gui_running = false;
            pthread_mutex_unlock(&g_system.mutex);
        }
    }
#endif

    // Esperar cierre ordenado de ambos hilos principales
    pthread_join(thread_cli, nullptr);
    pthread_join(thread_cpu, nullptr);

#ifdef ENABLE_GUI
    cleanup_memory_gui();
#endif

    std::cout << "[SISTEMA]: Simulación finalizada exitosamente.\n";
    return 0;
}
