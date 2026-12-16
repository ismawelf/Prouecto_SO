#ifndef GUI_H
#define GUI_H

// Ejecuta la ventana interactiva de visualización de memoria (Qt6).
// Debe invocarse desde el hilo principal de la aplicación.
void run_memory_gui();

// Libera limpiamente la instancia de QApplication antes de salir de main().
void cleanup_memory_gui();

#endif // GUI_H
