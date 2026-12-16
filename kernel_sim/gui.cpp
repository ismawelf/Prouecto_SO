#ifdef ENABLE_GUI

#include "gui.h"
#include "system_state.h"

#include <QApplication>
#include <QComboBox>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QProgressBar>
#include <QPushButton>
#include <QSplitter>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include <array>
#include <iomanip>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace {

// Paleta de colores distinguibles por PID para colorear los 8 marcos de RAM
const std::array<QString, 8> PID_COLORS = {
    "#2563EB", // Azul
    "#059669", // Esmeralda
    "#D97706", // Ámbar
    "#7C3AED", // Violeta
    "#DB2777", // Rosa
    "#0891B2", // Cian
    "#EA580C", // Naranja
    "#4F46E5"  // Índigo
};

QString colorForPid(int pid) {
    if (pid <= 0) return "#334155";
    return PID_COLORS[(pid - 1) % PID_COLORS.size()];
}

// Snapshot liviano tomado bajo mutex para refrescar la UI sin bloquear el motor
struct GuiSnapshot {
    bool system_active = true;
    bool engine_running = false;
    int clock_ticks = 0;
    SchedAlgorithm sched_algo = SchedAlgorithm::RR;
    int quantum = 2;
    int running_pid = -1;
    std::string running_name;
    ReplacementPolicy repl_policy = ReplacementPolicy::FIFO;

    std::array<Frame, NUM_FRAMES> frames;
    std::map<int, PCB> process_table;
    std::map<int, PageTable> page_tables;
    std::vector<MemoryEvent> events;

    int used_frames = 0;
    int total_refs = 0;
    int page_hits = 0;
    int page_faults = 0;
    int total_replacements = 0;
};

GuiSnapshot captureSnapshot() {
    GuiSnapshot snap;
    pthread_mutex_lock(&g_system.mutex);
    snap.system_active = g_system.is_system_active;
    snap.engine_running = g_system.is_engine_running;
    snap.clock_ticks = g_system.clock_ticks;
    snap.sched_algo = g_system.active_algorithm;
    snap.quantum = g_system.quantum;
    snap.running_pid = g_system.running_pid;
    if (snap.running_pid != -1 && g_system.process_table.count(snap.running_pid)) {
        snap.running_name = g_system.process_table[snap.running_pid].name;
    }
    snap.repl_policy = g_system.mmu.getPolicy();
    snap.frames = g_system.mmu.getFrames();
    snap.process_table = g_system.process_table;
    snap.page_tables = g_system.mmu.getAllPageTables();
    snap.events = g_system.mmu.getEventLog();
    snap.used_frames = g_system.mmu.getUsedFrameCount();
    snap.total_refs = g_system.mmu.getTotalReferences();
    snap.page_hits = g_system.mmu.getPageHits();
    snap.page_faults = g_system.mmu.getPageFaults();
    snap.total_replacements = g_system.mmu.getTotalReplacements();
    pthread_mutex_unlock(&g_system.mutex);
    return snap;
}

std::unique_ptr<QApplication> g_qt_app;

} // namespace

void cleanup_memory_gui() {
    g_qt_app.reset();
}

void run_memory_gui() {
    // Reutilizar una única instancia de QApplication con argumentos estáticos seguros
    static int qt_argc = 1;
    static char qt_arg0[] = "kernel_sim";
    static char* qt_argv[] = {qt_arg0, nullptr};

    if (!g_qt_app) {
        g_qt_app = std::make_unique<QApplication>(qt_argc, qt_argv);
    }

    QWidget window;
    window.setWindowTitle("KernelSim Fase II - Monitor de Memoria Paginada (MMU)");
    window.resize(1100, 720);
    window.setStyleSheet(R"(
        QWidget {
            background-color: #0F172A;
            color: #E2E8F0;
            font-family: 'Segoe UI', 'Ubuntu', 'DejaVu Sans', sans-serif;
            font-size: 13px;
        }
        QFrame#Card {
            background-color: #1E293B;
            border: 1px solid #334155;
            border-radius: 10px;
        }
        QLabel#Title {
            font-size: 16px;
            font-weight: 700;
            color: #F8FAFC;
        }
        QLabel#SectionTitle {
            font-size: 14px;
            font-weight: 700;
            color: #93C5FD;
        }
        QPushButton {
            background-color: #2563EB;
            color: #FFFFFF;
            border: none;
            border-radius: 6px;
            padding: 6px 14px;
            font-weight: 600;
        }
        QPushButton:hover {
            background-color: #1D4ED8;
        }
        QComboBox {
            background-color: #0F172A;
            border: 1px solid #475569;
            border-radius: 6px;
            padding: 4px 10px;
            color: #F8FAFC;
        }
        QTableWidget {
            background-color: #0F172A;
            border: 1px solid #334155;
            gridline-color: #1E293B;
            border-radius: 6px;
        }
        QHeaderView::section {
            background-color: #1E293B;
            color: #CBD5E1;
            padding: 5px;
            border: none;
            font-weight: 600;
        }
        QListWidget {
            background-color: #0B1120;
            border: 1px solid #334155;
            border-radius: 6px;
            font-family: 'JetBrains Mono', 'DejaVu Sans Mono', monospace;
            font-size: 12px;
        }
        QProgressBar {
            background-color: #0F172A;
            border: 1px solid #334155;
            border-radius: 6px;
            text-align: center;
            color: #F8FAFC;
            font-weight: 600;
            height: 22px;
        }
        QProgressBar::chunk {
            background-color: #3B82F6;
            border-radius: 5px;
        }
    )");

    auto* root_layout = new QVBoxLayout(&window);
    root_layout->setSpacing(10);
    root_layout->setContentsMargins(14, 14, 14, 14);

    // ------------------------------------------------------------------------
    // Barra superior de estado y controles rápidos
    // ------------------------------------------------------------------------
    auto* top_card = new QFrame();
    top_card->setObjectName("Card");
    auto* top_layout = new QHBoxLayout(top_card);
    top_layout->setContentsMargins(14, 10, 14, 10);

    auto* title_lbl = new QLabel("MMU Monitor · RAM 64 KB (8 Marcos × 8 KB)");
    title_lbl->setObjectName("Title");
    auto* status_lbl = new QLabel("Tick: 0 | PAUSADO | Sched: RR | RUNNING: IDLE");
    status_lbl->setStyleSheet("color: #CBD5E1; font-weight: 600;");

    auto* policy_lbl = new QLabel("Reemplazo:");
    auto* policy_combo = new QComboBox();
    policy_combo->addItem("FIFO");
    policy_combo->addItem("LRU");

    auto* toggle_btn = new QPushButton("Iniciar");

    top_layout->addWidget(title_lbl);
    top_layout->addSpacing(16);
    top_layout->addWidget(status_lbl, 1);
    top_layout->addWidget(policy_lbl);
    top_layout->addWidget(policy_combo);
    top_layout->addWidget(toggle_btn);
    root_layout->addWidget(top_card);

    // ------------------------------------------------------------------------
    // Sección central: Mapa de RAM (izq) + Tabla de Páginas (der)
    // ------------------------------------------------------------------------
    auto* middle_layout = new QHBoxLayout();
    middle_layout->setSpacing(10);

    // Panel Izquierdo: 8 Marcos de RAM
    auto* ram_card = new QFrame();
    ram_card->setObjectName("Card");
    auto* ram_layout = new QVBoxLayout(ram_card);
    ram_layout->setContentsMargins(14, 12, 14, 12);

    auto* ram_title = new QLabel("Mapa Físico de Memoria Principal (Conjunto Residente: 3 marcos)");
    ram_title->setObjectName("SectionTitle");
    ram_layout->addWidget(ram_title);

    auto* grid = new QGridLayout();
    grid->setSpacing(10);

    struct FrameCardWidgets {
        QFrame* container;
        QLabel* header;
        QLabel* body;
        QLabel* footer;
    };
    std::array<FrameCardWidgets, NUM_FRAMES> frame_cards{};

    for (int i = 0; i < NUM_FRAMES; ++i) {
        auto* card = new QFrame();
        card->setObjectName("FrameCard");
        card->setMinimumHeight(88);
        auto* vbox = new QVBoxLayout(card);
        vbox->setContentsMargins(10, 8, 10, 8);
        vbox->setSpacing(2);

        auto* header = new QLabel(QString("Marco 0%1").arg(i));
        header->setStyleSheet("font-weight: 700; font-size: 12px; color: #CBD5E1; background: transparent; border: none;");
        auto* body = new QLabel("[ FREE ]");
        body->setStyleSheet("font-weight: 700; font-size: 14px; color: #94A3B8; background: transparent; border: none;");
        auto* footer = new QLabel("8 KB disponibles");
        footer->setStyleSheet("font-size: 11px; color: #94A3B8; background: transparent; border: none;");

        vbox->addWidget(header);
        vbox->addWidget(body);
        vbox->addWidget(footer);

        int row = i % 4;
        int col = i / 4;
        grid->addWidget(card, row, col);
        frame_cards[i] = {card, header, body, footer};
    }

    ram_layout->addLayout(grid, 1);

    auto* ram_bar = new QProgressBar();
    ram_bar->setRange(0, NUM_FRAMES);
    ram_bar->setValue(0);
    ram_bar->setFormat("Marcos Ocupados: %v / %m (%p%)");
    ram_layout->addWidget(ram_bar);

    // Panel Derecho: Tabla de Páginas del Proceso Seleccionado
    auto* pt_card = new QFrame();
    pt_card->setObjectName("Card");
    auto* pt_layout = new QVBoxLayout(pt_card);
    pt_layout->setContentsMargins(14, 12, 14, 12);

    auto* pt_header_row = new QHBoxLayout();
    auto* pt_title = new QLabel("Tabla de Páginas (MMU)");
    pt_title->setObjectName("SectionTitle");
    auto* proc_combo = new QComboBox();
    proc_combo->setMinimumWidth(210);
    pt_header_row->addWidget(pt_title);
    pt_header_row->addStretch();
    pt_header_row->addWidget(proc_combo);
    pt_layout->addLayout(pt_header_row);

    auto* pt_info_lbl = new QLabel("Cree o cargue un proceso desde la CLI para inspeccionar su Tabla de Páginas.");
    pt_info_lbl->setWordWrap(true);
    pt_info_lbl->setStyleSheet("color: #CBD5E1; font-size: 12px;");
    pt_layout->addWidget(pt_info_lbl);

    auto* pt_table = new QTableWidget(0, 5);
    pt_table->setHorizontalHeaderLabels({"Pág. Lógica", "Marco", "Bit P", "Tick Carga", "Últ. Uso"});
    pt_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    pt_table->verticalHeader()->setVisible(false);
    pt_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    pt_table->setSelectionMode(QAbstractItemView::NoSelection);
    pt_layout->addWidget(pt_table, 1);

    middle_layout->addWidget(ram_card, 5);
    middle_layout->addWidget(pt_card, 5);
    root_layout->addLayout(middle_layout, 3);

    // ------------------------------------------------------------------------
    // Panel Inferior: Historial de Hits, Faults y Reemplazos en Vivo
    // ------------------------------------------------------------------------
    auto* log_card = new QFrame();
    log_card->setObjectName("Card");
    auto* log_layout = new QVBoxLayout(log_card);
    log_layout->setContentsMargins(14, 10, 14, 10);

    auto* log_header = new QHBoxLayout();
    auto* log_title = new QLabel("Historial en Vivo de Accesos a Memoria (Page Hits / Page Faults / Reemplazos)");
    log_title->setObjectName("SectionTitle");
    auto* summary_lbl = new QLabel("Refs: 0 | Hits: 0 (0.0%) | Faults: 0 (0.0%) | Reemplazos: 0");
    summary_lbl->setStyleSheet("font-weight: 600; color: #F8FAFC;");
    log_header->addWidget(log_title);
    log_header->addStretch();
    log_header->addWidget(summary_lbl);
    log_layout->addLayout(log_header);

    auto* log_list = new QListWidget();
    log_layout->addWidget(log_list, 1);
    root_layout->addWidget(log_card, 2);

    // ------------------------------------------------------------------------
    // Acciones interactivas desde la ventana
    // ------------------------------------------------------------------------
    QObject::connect(toggle_btn, &QPushButton::clicked, [&]() {
        pthread_mutex_lock(&g_system.mutex);
        g_system.is_engine_running = !g_system.is_engine_running;
        pthread_mutex_unlock(&g_system.mutex);
    });

    QObject::connect(policy_combo, &QComboBox::currentTextChanged, [&](const QString& text) {
        pthread_mutex_lock(&g_system.mutex);
        if (text == "FIFO") {
            g_system.mmu.setPolicy(ReplacementPolicy::FIFO);
        } else if (text == "LRU") {
            g_system.mmu.setPolicy(ReplacementPolicy::LRU);
        }
        pthread_mutex_unlock(&g_system.mutex);
    });

    // ------------------------------------------------------------------------
    // Timer de refresco periódico (cada 150 ms)
    // ------------------------------------------------------------------------
    size_t rendered_events = 0;
    int selected_pid = -1;

    QObject::connect(proc_combo, QOverload<int>::of(&QComboBox::currentIndexChanged), [&](int idx) {
        if (idx >= 0) {
            selected_pid = proc_combo->itemData(idx).toInt();
        }
    });

    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, [&]() {
        GuiSnapshot snap = captureSnapshot();

        // Si el usuario escribió 'exit' en la CLI, cerrar automáticamente la GUI
        if (!snap.system_active) {
            window.close();
            return;
        }

        // Actualizar barra superior
        QString sched_str = (snap.sched_algo == SchedAlgorithm::RR)
                                ? QString("RR (Q=%1)").arg(snap.quantum)
                                : QString("SRTF");
        QString run_str = (snap.running_pid != -1)
                              ? QString("PID %1 (%2)").arg(snap.running_pid).arg(QString::fromStdString(snap.running_name))
                              : QString("IDLE");
        status_lbl->setText(QString("Tick: %1  |  %2  |  Sched: %3  |  RUNNING: %4")
                                .arg(snap.clock_ticks)
                                .arg(snap.engine_running ? "EJECUTANDO" : "PAUSADO")
                                .arg(sched_str)
                                .arg(run_str));

        toggle_btn->setText(snap.engine_running ? "Pausar" : "Iniciar");
        toggle_btn->setStyleSheet(snap.engine_running
                                      ? "background-color: #D97706; color: white; border-radius: 6px; padding: 6px 14px; font-weight: 600;"
                                      : "background-color: #059669; color: white; border-radius: 6px; padding: 6px 14px; font-weight: 600;");

        // Sincronizar combo de política sin disparar señal recursiva
        QString active_pol = QString::fromStdString(policyToString(snap.repl_policy));
        if (policy_combo->currentText() != active_pol) {
            policy_combo->blockSignals(true);
            policy_combo->setCurrentText(active_pol);
            policy_combo->blockSignals(false);
        }

        // Actualizar los 8 marcos físicos de RAM
        for (int i = 0; i < NUM_FRAMES; ++i) {
            const Frame& f = snap.frames[i];
            auto& fc = frame_cards[i];
            if (f.is_free) {
                fc.container->setStyleSheet(
                    "QFrame#FrameCard { background-color: #0F172A; border: 1px dashed #334155; border-radius: 8px; }");
                fc.header->setText(QString("Marco 0%1").arg(i));
                fc.header->setStyleSheet("font-weight: 700; font-size: 12px; color: #94A3B8; background: transparent; border: none;");
                fc.body->setText("[ FREE ]");
                fc.body->setStyleSheet("font-weight: 700; font-size: 14px; color: #64748B; background: transparent; border: none;");
                fc.footer->setText("8 KB disponibles");
                fc.footer->setStyleSheet("font-size: 11px; color: #64748B; background: transparent; border: none;");
            } else {
                QString bg = colorForPid(f.pid);
                bool is_running = (f.pid == snap.running_pid);
                QString border = is_running ? "2px solid #FACC15" : "1px solid #F8FAFC";
                fc.container->setStyleSheet(
                    QString("QFrame#FrameCard { background-color: %1; border: %2; border-radius: 8px; }").arg(bg, border));

                QString pname = "";
                if (snap.process_table.count(f.pid)) {
                    pname = QString::fromStdString(snap.process_table[f.pid].name);
                }
                fc.header->setText(QString("Marco 0%1 %2").arg(i).arg(is_running ? "★ RUNNING" : ""));
                fc.header->setStyleSheet("font-weight: 700; font-size: 12px; color: #F8FAFC; background: transparent; border: none;");
                fc.body->setText(QString("PID %1 · Pág %2").arg(f.pid).arg(f.page_number));
                fc.body->setStyleSheet("font-weight: 700; font-size: 15px; color: #FFFFFF; background: transparent; border: none;");
                fc.footer->setText(QString("Proceso: %1 (8 KB)").arg(pname));
                fc.footer->setStyleSheet("font-size: 11px; color: #E2E8F0; background: transparent; border: none;");
            }
        }
        ram_bar->setValue(snap.used_frames);

        // Sincronizar selector de procesos para la Tabla de Páginas
        if (proc_combo->count() != static_cast<int>(snap.page_tables.size())) {
            int prev_pid = selected_pid;
            proc_combo->blockSignals(true);
            proc_combo->clear();
            int target_idx = 0;
            int idx = 0;
            for (const auto& kv : snap.page_tables) {
                int pid = kv.first;
                const auto& pt = kv.second;
                QString st = snap.process_table.count(pid)
                                 ? QString::fromStdString(stateToString(snap.process_table[pid].state))
                                 : "?";
                proc_combo->addItem(QString("PID %1 - %2 [%3]")
                                        .arg(pid)
                                        .arg(QString::fromStdString(pt.process_name))
                                        .arg(st),
                                    pid);
                if (pid == prev_pid) target_idx = idx;
                idx++;
            }
            if (proc_combo->count() > 0) {
                proc_combo->setCurrentIndex(target_idx);
                selected_pid = proc_combo->itemData(target_idx).toInt();
            }
            proc_combo->blockSignals(false);
        } else {
            // Actualizar texto de estado de cada ítem
            for (int i = 0; i < proc_combo->count(); ++i) {
                int pid = proc_combo->itemData(i).toInt();
                if (snap.page_tables.count(pid) && snap.process_table.count(pid)) {
                    const auto& pt = snap.page_tables[pid];
                    QString st = QString::fromStdString(stateToString(snap.process_table[pid].state));
                    proc_combo->setItemText(i, QString("PID %1 - %2 [%3]")
                                                   .arg(pid)
                                                   .arg(QString::fromStdString(pt.process_name))
                                                   .arg(st));
                }
            }
        }

        // Renderizar Tabla de Páginas del proceso seleccionado
        if (selected_pid != -1 && snap.page_tables.count(selected_pid)) {
            const auto& pt = snap.page_tables[selected_pid];
            int executed_ticks = 0;
            if (snap.process_table.count(selected_pid)) {
                const auto& pcb = snap.process_table[selected_pid];
                executed_ticks = pcb.initial_burst - pcb.remaining_burst;
            }

            QString seq_str = "[";
            for (size_t i = 0; i < pt.ref_string.size(); ++i) {
                if (static_cast<int>(i) == executed_ticks) {
                    seq_str += QString(">%1<").arg(pt.ref_string[i]);
                } else {
                    seq_str += QString::number(pt.ref_string[i]);
                }
                if (i + 1 < pt.ref_string.size()) seq_str += ", ";
            }
            seq_str += "]";

            pt_info_lbl->setText(
                QString("Tamaño: %1 KB  |  Páginas: %2  |  Marcos Residentes: %3/%4\nSecuencia (%5 ticks): %6")
                    .arg(pt.size_kb)
                    .arg(pt.total_pages)
                    .arg(pt.resident_frames)
                    .arg(MAX_RESIDENT_FRAMES)
                    .arg(pt.ref_string.size())
                    .arg(seq_str));

            pt_table->setRowCount(pt.total_pages);
            for (int p = 0; p < pt.total_pages; ++p) {
                const auto& e = pt.entries[p];
                auto makeItem = [&](const QString& text) {
                    auto* item = new QTableWidgetItem(text);
                    item->setTextAlignment(Qt::AlignCenter);
                    if (e.present) {
                        item->setBackground(QColor("#064E3B"));
                        item->setForeground(QColor("#ECFDF5"));
                    } else {
                        item->setBackground(QColor("#0F172A"));
                        item->setForeground(QColor("#94A3B8"));
                    }
                    return item;
                };

                pt_table->setItem(p, 0, makeItem(QString::number(p)));
                pt_table->setItem(p, 1, makeItem(e.present ? QString::number(e.frame_number) : "-"));
                pt_table->setItem(p, 2, makeItem(e.present ? "1" : "0"));
                pt_table->setItem(p, 3, makeItem(e.present ? QString::number(e.load_tick) : "-"));
                pt_table->setItem(p, 4, makeItem(e.present ? QString::number(e.last_used_tick) : "-"));
            }
        }

        // Añadir solo eventos nuevos al historial para evitar parpadeos
        if (snap.events.size() > rendered_events) {
            for (size_t i = rendered_events; i < snap.events.size(); ++i) {
                const auto& ev = snap.events[i];
                std::ostringstream oss;
                oss << "[Tick " << ev.tick << "] PID " << ev.pid << " (" << ev.process_name
                    << ") -> Ref Pág " << ev.requested_page << " : ";

                QColor text_color("#E2E8F0");
                if (ev.is_hit) {
                    oss << "PAGE HIT   -> En Marco " << ev.frame_number;
                    text_color = QColor("#34D399");
                } else if (!ev.is_replacement) {
                    oss << "PAGE FAULT -> Asignado Marco " << ev.frame_number;
                    text_color = QColor("#FBBF24");
                } else {
                    oss << "PAGE FAULT -> REEMPLAZO " << policyToString(ev.policy)
                        << ": Sale Pág " << ev.victim_page << " (Marco " << ev.frame_number
                        << (ev.policy == ReplacementPolicy::LRU ? ", Ult. uso: Tick " : ", Carga: Tick ")
                        << ev.victim_metric_tick << "), Entra Pág " << ev.requested_page;
                    text_color = QColor("#F87171");
                }

                auto* item = new QListWidgetItem(QString::fromStdString(oss.str()));
                item->setForeground(text_color);
                log_list->addItem(item);
            }
            rendered_events = snap.events.size();
            log_list->scrollToBottom();
        }

        // Actualizar métricas resumidas
        double hit_pct = (snap.total_refs > 0) ? (100.0 * snap.page_hits / snap.total_refs) : 0.0;
        double fault_pct = (snap.total_refs > 0) ? (100.0 * snap.page_faults / snap.total_refs) : 0.0;
        summary_lbl->setText(QString("Refs: %1  |  Hits: %2 (%3%)  |  Faults: %4 (%5%)  |  Reemplazos: %6")
                                 .arg(snap.total_refs)
                                 .arg(snap.page_hits)
                                 .arg(hit_pct, 0, 'f', 1)
                                 .arg(snap.page_faults)
                                 .arg(fault_pct, 0, 'f', 1)
                                 .arg(snap.total_replacements));
    });

    timer.start(150);
    window.show();
    g_qt_app->exec();
    timer.stop();
}

#endif // ENABLE_GUI
