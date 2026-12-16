/**
 * @file memory_report.cpp
 * @brief Implementación del formato de `mem`, `pagetable` y `pagefaults`.
 */
#include "memory_report.hpp"

#include <algorithm>
#include <cstdio>
#include <sstream>
#include <vector>

#include "parser.hpp"

namespace sim {

namespace {

constexpr std::size_t kRuleWidth = 50;       ///< Ancho de las líneas de '=' del enunciado.
constexpr std::size_t kPageColumn = 12;      ///< "Pág. Lógica " (con el espacio antes de la barra).
constexpr std::size_t kFrameColumn = 14;     ///< " Marco Físico ".
constexpr std::size_t kPresenceColumn = 19;  ///< " Bit Presencia (P) ".
constexpr std::size_t kMapColumnGap = 4;     ///< Espacios entre las dos columnas de `mem`.

/// Centra `text` en `width` columnas; si sobra un espacio, queda a la derecha.
std::string center(const std::string& text, std::size_t width) {
    const std::size_t length = displayWidth(text);
    if (length >= width) return text;
    const std::size_t left = (width - length) / 2;
    return std::string(left, ' ') + text + std::string(width - length - left, ' ');
}

/// Número con ceros a la izquierda: los marcos se escriben 00, 01, ... 07.
std::string twoDigits(int value) { return (value < 10 ? "0" : "") + std::to_string(value); }

/// Porcentaje con `decimals` decimales, sin depender de la configuración regional.
std::string percent(double value, int decimals) {
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%.*f", decimals, value);
    return std::string(buffer) + "%";
}

/// "Marco 03 : [PID 2 - Pág 0]" o "Marco 05 : [FREE]".
std::string frameCell(int index, const Frame& frame) {
    std::string cell = "Marco " + twoDigits(index) + " : ";
    if (frame.isFree()) return cell + "[FREE]";
    return cell + "[PID " + std::to_string(frame.pid) + " - Pág " + std::to_string(frame.page) + "]";
}

/// "[0, 1, 2, 0, 3]"; una secuencia muy larga se corta y se indica cuántas referencias faltan.
std::string referencesText(const std::vector<int>& references) {
    std::string text = "[";
    const std::size_t shown = std::min(references.size(), kMaxShownReferences);
    for (std::size_t i = 0; i < shown; ++i) {
        if (i > 0) text += ", ";
        text += std::to_string(references[i]);
    }
    if (references.size() > shown) text += ", ... (+" + std::to_string(references.size() - shown) + " más)";
    return text + "]";
}

/// Columna Info: la marca de tiempo que usa el algoritmo activo para elegir a la víctima.
std::string entryInfo(const PageTableEntry& entry, ReplacementKind replacement) {
    if (!entry.present) return "No cargada";
    if (replacement == ReplacementKind::LRU) {
        return "Último uso: " + std::to_string(entry.lastUseTick) + " (carga: " + std::to_string(entry.loadTick) + ")";
    }
    return "Tick carga: " + std::to_string(entry.loadTick);
}

}  // namespace

std::string frameUsageText(const FrameTable& frames) {
    const long used = std::count_if(frames.begin(), frames.end(), [](const Frame& frame) { return !frame.isFree(); });
    return std::to_string(used) + " / " + std::to_string(kFrameCount) + " (" +
           percent(100.0 * static_cast<double>(used) / kFrameCount, 2) + ")";
}

std::string renderMemoryMap(const FrameTable& frames, ReplacementKind replacement) {
    const std::string rule(kRuleWidth, '=');
    std::ostringstream out;
    out << rule << '\n'
        << "       MAPA DE MEMORIA PRINCIPAL (" << kRamSizeKb << " KB / " << kFrameCount << " Marcos de "
        << kPageSizeKb << " KB)\n"
        << "       Política de Reemplazo: " << replacementName(replacement) << " | Conjunto Residente: "
        << kResidentSetLimit << " marcos\n"
        << rule << '\n';

    // Dos columnas: los marcos 0-3 a la izquierda y los 4-7 a la derecha.
    const int rows = (kFrameCount + 1) / 2;
    std::vector<std::string> left;
    std::size_t leftWidth = 0;
    for (int row = 0; row < rows; ++row) {
        left.push_back(frameCell(row, frames[static_cast<std::size_t>(row)]));
        leftWidth = std::max(leftWidth, displayWidth(left.back()));
    }
    for (int row = 0; row < rows; ++row) {
        const int right = row + rows;
        if (right < kFrameCount) {
            out << padRight(left[static_cast<std::size_t>(row)], leftWidth + kMapColumnGap)
                << frameCell(right, frames[static_cast<std::size_t>(right)]) << '\n';
        } else {
            out << left[static_cast<std::size_t>(row)] << '\n';
        }
    }

    out << rule << '\n' << "Marcos Ocupados: " << frameUsageText(frames) << '\n';
    return out.str();
}

std::string renderPageTable(const ProcessMemoryView& view) {
    const PCB& pcb = view.pcb;
    const ProcessMemory& memory = view.memory;
    const std::string rule(kRuleWidth, '=');
    std::ostringstream out;
    out << rule << '\n'
        << "     TABLA DE PÁGINAS - Proceso: " << pcb.name << " (PID: " << pcb.pid << ")\n"
        << "     Tamaño: " << memory.sizeKb << " KB | Total Páginas: " << memory.pageTable.pageCount()
        << " | Marcos: " << memory.pageTable.residentCount() << '/' << kResidentSetLimit << '\n'
        << "     Secuencia Generada (" << memory.references.size() << " ticks): "
        << referencesText(memory.references) << '\n'
        << rule << '\n';

    const std::string header = "Pág. Lógica | Marco Físico | Bit Presencia (P) | Info (Carga/Uso)";
    out << header << '\n' << std::string(displayWidth(header), '-') << '\n';
    const std::vector<PageTableEntry>& entries = memory.pageTable.entries();
    for (std::size_t page = 0; page < entries.size(); ++page) {
        const PageTableEntry& entry = entries[page];
        out << center(std::to_string(page), kPageColumn) << '|'
            << center(entry.present ? std::to_string(entry.frame) : "-", kFrameColumn) << '|'
            << center(entry.present ? "1" : "0", kPresenceColumn) << "| "
            << entryInfo(entry, view.replacement) << '\n';
    }
    out << rule << '\n';

    // Avance sobre la secuencia: cuántas referencias ya resolvió la MMU y cuál sigue.
    const long resolved = pcb.executedTime();
    out << "Referencias resueltas: " << resolved << " de " << memory.references.size() << " | Hits: "
        << memory.hits << " | Faults: " << memory.faults << " | ";
    if (pcb.isFinished()) {
        out << "Proceso TERMINATED: marcos liberados";
    } else {
        out << "Próxima: Pág " << memory.references[static_cast<std::size_t>(resolved)];
    }
    out << '\n';
    return out.str();
}

std::string renderMemoryEvent(const MemoryEvent& event, const std::string& name) {
    std::ostringstream out;
    out << "[Tick " << event.tick << "] PID " << event.pid << " (" << name << ") -> Ref Pág " << event.page << " : ";
    switch (event.outcome) {
        case AccessOutcome::Hit:
            out << "PAGE HIT   -> En Marco " << event.frame;
            break;
        case AccessOutcome::Loaded:
            out << "PAGE FAULT -> Asignado Marco " << event.frame;
            break;
        case AccessOutcome::Replaced: {
            const bool global = event.cause == ReplacementCause::RamFullGlobal;
            out << "PAGE FAULT (" << (event.cause == ReplacementCause::QuotaFull ? "Cuota llena" : "RAM llena")
                << ") -> REEMPLAZO " << (global ? "GLOBAL " : "") << replacementName(event.algorithm)
                << ": Sale Pág " << event.victimPage;
            // Solo en el reemplazo global la víctima es de otro proceso: hay que decir de cuál.
            if (global) out << " del PID " << event.victimPid;
            out << " (Marco " << event.frame << "), Entra Pág " << event.page;
            break;
        }
    }
    return out.str();
}

std::string renderPageFaults(const MemorySnapshot& snapshot) {
    std::ostringstream out;
    out << "HISTORIAL DE FALLOS DE PÁGINA Y REEMPLAZOS:\n";
    if (snapshot.omittedEvents > 0) {
        out << "(se omiten las " << snapshot.omittedEvents
            << " referencias más antiguas; el resumen las cuenta todas)\n";
    }
    if (snapshot.events.empty() && snapshot.omittedEvents == 0) {
        out << "(sin referencias todavía: ningún proceso ha usado la CPU)\n";
    }
    for (const MemoryEvent& event : snapshot.events) {
        const auto name = snapshot.names.find(event.pid);
        out << renderMemoryEvent(event, name != snapshot.names.end() ? name->second : "?") << '\n';
    }

    const MemoryStats& stats = snapshot.stats;
    out << "\nRESUMEN DE MEMORIA:\n"
        << "- Total Referencias : " << stats.references << '\n'
        << "- Page Hits         : " << stats.hits << " (" << percent(stats.hitRate(), 1) << ")\n"
        << "- Page Faults       : " << stats.faults << " (" << percent(stats.faultRate(), 1) << ")\n"
        << "- Total Reemplazos  : " << stats.replacements << '\n';
    return out.str();
}

}  // namespace sim
