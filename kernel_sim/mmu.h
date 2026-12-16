#ifndef MMU_H
#define MMU_H

#include <array>
#include <map>
#include <random>
#include <string>
#include <vector>

// ============================================================================
// Constantes fijas de la arquitectura de memoria (Fase II)
// ============================================================================
constexpr int RAM_SIZE_KB = 64;                          // Capacidad total de RAM: 64 KB
constexpr int PAGE_SIZE_KB = 8;                          // Tamaño de página / marco: 8 KB
constexpr int NUM_FRAMES = RAM_SIZE_KB / PAGE_SIZE_KB;   // 8 marcos físicos (0..7)
constexpr int MAX_RESIDENT_FRAMES = 3;                   // Conjunto residente máximo por proceso

// Políticas de reemplazo de páginas soportadas
enum class ReplacementPolicy {
    FIFO, // First-In, First-Out
    LRU   // Least Recently Used
};

inline std::string policyToString(ReplacementPolicy policy) {
    switch (policy) {
        case ReplacementPolicy::FIFO: return "FIFO";
        case ReplacementPolicy::LRU:  return "LRU";
        default:                      return "UNKNOWN";
    }
}

// ============================================================================
// Marco físico en la Memoria Principal (RAM)
// ============================================================================
struct Frame {
    bool is_free;     // true si el marco está libre (FREE)
    int pid;          // PID del proceso propietario (-1 si FREE)
    int page_number;  // Número de página lógica cargada (-1 si FREE)

    Frame() : is_free(true), pid(-1), page_number(-1) {}
};

// ============================================================================
// Entrada individual en la Tabla de Páginas de un proceso
// ============================================================================
struct PageTableEntry {
    int frame_number;   // Marco físico asignado (-1 si no está cargada)
    bool present;       // Bit de Presencia (P): true = 1 en RAM, false = 0 fuera
    int load_tick;      // Tick en que fue cargada a RAM (usado por FIFO)
    int last_used_tick; // Último tick de acceso en RAM (usado por LRU)

    PageTableEntry()
        : frame_number(-1), present(false), load_tick(-1), last_used_tick(-1) {}
};

// ============================================================================
// Tabla de Páginas por proceso (vinculada al PCB únicamente por PID)
// ============================================================================
struct PageTable {
    int pid;                                // Vínculo lógico con el PCB
    std::string process_name;               // Nombre del proceso (para reportes)
    int size_kb;                            // Tamaño lógico solicitado en KB
    int total_pages;                        // ceil(size_kb / 8.0)
    int resident_frames;                    // Cantidad actual de marcos en RAM (0..3)
    std::vector<PageTableEntry> entries;    // Entradas indexadas por número de página lógica
    std::vector<int> ref_string;            // Secuencia aleatoria de referencias (longitud = burst)

    PageTable()
        : pid(0), process_name(""), size_kb(0), total_pages(0), resident_frames(0) {}
};

// ============================================================================
// Registro cronológico de accesos a memoria (Hits, Faults y Reemplazos)
// ============================================================================
struct MemoryEvent {
    int tick;                     // Tick del reloj global en que ocurrió el acceso
    int pid;                      // PID del proceso solicitante
    std::string process_name;     // Nombre del proceso solicitante
    int requested_page;           // Página lógica solicitada
    bool is_hit;                  // true = Page Hit, false = Page Fault
    int frame_number;             // Marco físico donde quedó/estaba la página
    bool is_replacement;          // true si hubo reemplazo por cuota llena o RAM llena
    bool is_global_fallback;      // true solo si la RAM global (8 marcos) se llenó sin marcos propios
    ReplacementPolicy policy;     // Política aplicada en caso de reemplazo
    int victim_pid;               // PID de la víctima (igual a pid en reemplazo local)
    int victim_page;              // Página lógica expulsada (-1 si no hubo reemplazo)
    int victim_metric_tick;       // Tick de carga (FIFO) o de último uso (LRU) de la víctima

    MemoryEvent()
        : tick(0), pid(0), process_name(""), requested_page(-1), is_hit(false),
          frame_number(-1), is_replacement(false), is_global_fallback(false),
          policy(ReplacementPolicy::FIFO), victim_pid(-1), victim_page(-1),
          victim_metric_tick(-1) {}
};

// ============================================================================
// Unidad de Gestión de Memoria (MMU) - Responsabilidad Única
// ============================================================================
class MemoryManager {
public:
    MemoryManager();

    // Configura o consulta la política de reemplazo activa (FIFO por defecto)
    void setPolicy(ReplacementPolicy policy);
    ReplacementPolicy getPolicy() const;

    // Registra un nuevo proceso en la MMU generando su Tabla de Páginas y secuencia de referencias
    void registerProcess(int pid, const std::string& name, int size_kb, int burst_time);

    // Resuelve de forma síncrona el acceso a memoria en un tick de CPU
    MemoryEvent accessPage(int pid, int ref_index, int current_tick);

    // Libera inmediatamente todos los marcos físicos ocupados por un proceso al finalizar
    void freeProcessFrames(int pid);

    // Consultas de solo lectura para CLI y GUI
    const std::array<Frame, NUM_FRAMES>& getFrames() const;
    bool hasPageTable(int pid) const;
    const PageTable& getPageTable(int pid) const;
    const std::map<int, PageTable>& getAllPageTables() const;
    const std::vector<MemoryEvent>& getEventLog() const;

    int getUsedFrameCount() const;
    int getTotalReferences() const;
    int getPageHits() const;
    int getPageFaults() const;
    int getTotalReplacements() const;

private:
    std::array<Frame, NUM_FRAMES> ram_;
    std::map<int, PageTable> page_tables_;
    ReplacementPolicy policy_;
    std::vector<MemoryEvent> event_log_;

    int total_references_;
    int page_hits_;
    int page_faults_;
    int total_replacements_;

    std::mt19937 rng_;

    // Busca el primer marco libre en RAM; retorna -1 si todos están ocupados
    int findFreeFrame() const;

    // Selecciona la página víctima dentro del conjunto residente de un proceso (reemplazo local)
    int selectLocalVictimPage(const PageTable& pt) const;

    // Respaldo defensivo si los 8 marcos globales están llenos y un proceso con 0 marcos falla
    int selectGlobalFallbackFrame(int exclude_pid) const;
};

#endif // MMU_H
