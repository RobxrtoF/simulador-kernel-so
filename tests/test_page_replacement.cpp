/**
 * @file test_page_replacement.cpp
 * @brief Pruebas de la paginación bajo demanda y del reemplazo local FIFO / LRU.
 *
 * Los resultados esperados están calculados a mano. Dos casos vienen de
 * fuentes externas: el ejemplo del enunciado ([0, 1, 2, 0, 3]) y la cadena de
 * referencias de Silberschatz (cap. 9, figuras 9.12 y 9.15), que con 3 marcos
 * produce 15 fallos con FIFO y 12 con LRU.
 */
#include <random>
#include <stdexcept>
#include <vector>

#include "memory_manager.hpp"
#include "test_framework.hpp"

using namespace sim;

namespace {

/// Ejecuta la secuencia completa de `pid`, una referencia por tick, empezando en `firstTick`.
std::vector<MemoryEvent> runAll(MemoryManager& mmu, int pid, long firstTick = 1) {
    std::vector<MemoryEvent> events;
    const long length = static_cast<long>(mmu.find(pid)->references.size());
    for (long i = 0; i < length; ++i) events.push_back(mmu.access(pid, i, firstTick + i));
    return events;
}

/// Páginas expulsadas, en orden, dentro de una lista de eventos.
std::vector<int> victims(const std::vector<MemoryEvent>& events) {
    std::vector<int> pages;
    for (const MemoryEvent& event : events) {
        if (event.isReplacement()) pages.push_back(event.victimPage);
    }
    return pages;
}

/// Comprueba que el mapa de marcos y las tablas de páginas cuentan la misma historia.
void checkConsistency(const MemoryManager& mmu, const std::vector<int>& pids) {
    int usedByTables = 0;
    for (int pid : pids) {
        const ProcessMemory* process = mmu.find(pid);
        CHECK(process != nullptr);
        if (process == nullptr) continue;
        const PageTable& table = process->pageTable;
        CHECK(table.residentCount() <= kResidentSetLimit);  // nunca más de 3 marcos
        usedByTables += table.residentCount();
        for (int page : table.residentPages()) {
            const PageTableEntry& entry = table.entry(page);
            const Frame& frame = mmu.frames()[static_cast<std::size_t>(entry.frame)];
            CHECK_EQ(frame.pid, pid);    // el marco apunta de vuelta al proceso...
            CHECK_EQ(frame.page, page);  // ...y a la misma página
        }
    }
    CHECK_EQ(mmu.usedFrames(), usedByTables);
    CHECK(mmu.usedFrames() <= kFrameCount);
    CHECK_EQ(mmu.stats().hits + mmu.stats().faults, mmu.stats().references);
}

const std::vector<int> kSilberschatz = {7, 0, 1, 2, 0, 3, 0, 4, 2, 3, 0, 3, 2, 1, 2, 0, 1, 7, 0, 1};

}  // namespace

// ------------------------------------------------------------ ejemplo del enunciado

TEST_CASE("Reemplazo FIFO: ejemplo del enunciado [0, 1, 2, 0, 3]") {
    MemoryManager mmu(1);
    mmu.registerProcess(1, 32, std::vector<int>{0, 1, 2, 0, 3});
    const std::vector<MemoryEvent> events = runAll(mmu, 1);

    // Ticks 1 a 3: tres fallos que toman los marcos FREE 0, 1 y 2.
    for (int i = 0; i < 3; ++i) {
        CHECK(events[i].outcome == AccessOutcome::Loaded);
        CHECK_EQ(events[i].tick, static_cast<long>(i + 1));
        CHECK_EQ(events[i].page, i);
        CHECK_EQ(events[i].frame, i);
        CHECK(events[i].cause == ReplacementCause::None);
    }
    // Tick 4: la página 0 ya está en el marco 0 -> acierto.
    CHECK(events[3].outcome == AccessOutcome::Hit);
    CHECK_EQ(events[3].frame, 0);
    // Tick 5: cuota llena. FIFO expulsa la página 0 (cargada en el tick 1) aunque
    // se acabe de usar: el acierto del tick 4 no cambia el orden de llegada.
    CHECK(events[4].outcome == AccessOutcome::Replaced);
    CHECK(events[4].cause == ReplacementCause::QuotaFull);
    CHECK(events[4].algorithm == ReplacementKind::FIFO);
    CHECK_EQ(events[4].victimPage, 0);
    CHECK_EQ(events[4].victimPid, 1);
    CHECK_EQ(events[4].frame, 0);  // la página 3 hereda el marco 0

    CHECK_EQ(mmu.stats().references, 5L);
    CHECK_EQ(mmu.stats().hits, 1L);
    CHECK_EQ(mmu.stats().faults, 4L);
    CHECK_EQ(mmu.stats().replacements, 1L);
    CHECK_EQ(mmu.stats().hitRate(), 20.0);
    CHECK_EQ(mmu.stats().faultRate(), 80.0);

    const PageTable& table = mmu.find(1)->pageTable;
    CHECK(!table.entry(0).present);  // la víctima quedó con P = 0
    CHECK(table.entry(3).present);
    CHECK_EQ(table.entry(3).frame, 0);
    CHECK_EQ(table.entry(3).loadTick, 5L);
    CHECK_EQ(table.entry(1).loadTick, 2L);
    CHECK_EQ(table.entry(2).loadTick, 3L);
    CHECK_EQ(table.residentCount(), 3);
}

TEST_CASE("Tabla de páginas del enunciado al llegar al tick 3 (pagetable 1)") {
    MemoryManager mmu(1);
    mmu.registerProcess(1, 32, std::vector<int>{0, 1, 2, 0, 3});
    for (long i = 0; i < 3; ++i) mmu.access(1, i, i + 1);

    const PageTable& table = mmu.find(1)->pageTable;
    for (int page = 0; page < 3; ++page) {
        CHECK(table.entry(page).present);
        CHECK_EQ(table.entry(page).frame, page);
        CHECK_EQ(table.entry(page).loadTick, static_cast<long>(page + 1));
    }
    CHECK(!table.entry(3).present);  // «No cargada»
    CHECK_EQ(table.entry(3).frame, kNoFrame);
    CHECK_EQ(mmu.usedFrames(), 3);
}

TEST_CASE("Reemplazo LRU: en el ejemplo del enunciado la víctima es la página 1") {
    MemoryManager mmu(1);
    mmu.setPolicy(ReplacementKind::LRU);
    mmu.registerProcess(1, 32, std::vector<int>{0, 1, 2, 0, 3});
    const std::vector<MemoryEvent> events = runAll(mmu, 1);

    // Últimos usos antes del tick 5: página 0 -> tick 4, página 1 -> tick 2, página 2 -> tick 3.
    // La de uso más antiguo es la 1, que estaba en el marco 1.
    CHECK(events[4].outcome == AccessOutcome::Replaced);
    CHECK(events[4].algorithm == ReplacementKind::LRU);
    CHECK_EQ(events[4].victimPage, 1);
    CHECK_EQ(events[4].frame, 1);
    CHECK(mmu.find(1)->pageTable.entry(0).present);  // la 0 se salva por el acierto del tick 4
    CHECK_EQ(mmu.find(1)->pageTable.entry(0).lastUseTick, 4L);
    CHECK_EQ(mmu.find(1)->pageTable.entry(0).loadTick, 1L);
    CHECK_EQ(mmu.stats().faults, 4L);
    CHECK_EQ(mmu.stats().replacements, 1L);
}

// --------------------------------------------------------------- casos de los libros

TEST_CASE("Reemplazo FIFO: cadena de Silberschatz con 3 marcos -> 15 fallos") {
    MemoryManager mmu(1);
    mmu.registerProcess(1, 64, kSilberschatz);  // páginas 0..7
    const std::vector<MemoryEvent> events = runAll(mmu, 1);
    CHECK_EQ(mmu.stats().faults, 15L);
    CHECK_EQ(mmu.stats().hits, 5L);
    CHECK_EQ(mmu.stats().replacements, 12L);  // 15 fallos menos las 3 cargas iniciales
    CHECK(victims(events) == (std::vector<int>{7, 0, 1, 2, 3, 0, 4, 2, 3, 0, 1, 2}));
    CHECK_EQ(mmu.find(1)->pageTable.residentCount(), 3);
}

TEST_CASE("Reemplazo LRU: cadena de Silberschatz con 3 marcos -> 12 fallos") {
    MemoryManager mmu(1);
    mmu.setPolicy(ReplacementKind::LRU);
    mmu.registerProcess(1, 64, kSilberschatz);
    const std::vector<MemoryEvent> events = runAll(mmu, 1);
    CHECK_EQ(mmu.stats().faults, 12L);
    CHECK_EQ(mmu.stats().hits, 8L);
    CHECK_EQ(mmu.stats().replacements, 9L);
    CHECK(victims(events) == (std::vector<int>{7, 1, 2, 3, 0, 4, 0, 3, 2}));
}

TEST_CASE("Reemplazo: cadena de la anomalía de Belady (FIFO 9 fallos, LRU 10)") {
    const std::vector<int> belady = {1, 2, 3, 4, 1, 2, 5, 1, 2, 3, 4, 5};
    MemoryManager fifo(1);
    fifo.registerProcess(1, 48, belady);  // páginas 0..5
    CHECK(victims(runAll(fifo, 1)) == (std::vector<int>{1, 2, 3, 4, 1, 2}));
    CHECK_EQ(fifo.stats().faults, 9L);

    MemoryManager lru(1);
    lru.setPolicy(ReplacementKind::LRU);
    lru.registerProcess(1, 48, belady);
    CHECK(victims(runAll(lru, 1)) == (std::vector<int>{1, 2, 3, 4, 5, 1, 2}));
    CHECK_EQ(lru.stats().faults, 10L);
}

// ------------------------------------------------------------- reglas del enunciado

TEST_CASE("Paginación: un proceso con 3 páginas o menos nunca necesita reemplazo") {
    MemoryManager mmu(1);
    mmu.registerProcess(1, 24, std::vector<int>{2, 0, 1, 2, 2, 0, 1, 1, 0});
    runAll(mmu, 1);
    CHECK_EQ(mmu.stats().faults, 3L);  // un fallo por página, la primera vez
    CHECK_EQ(mmu.stats().hits, 6L);
    CHECK_EQ(mmu.stats().replacements, 0L);
    CHECK_EQ(mmu.usedFrames(), 3);
}

TEST_CASE("Paginación: los fallos toman el marco FREE de número más bajo") {
    MemoryManager mmu(1);
    mmu.registerProcess(1, 24, std::vector<int>{0, 1});
    mmu.registerProcess(2, 16, std::vector<int>{1, 0});
    CHECK_EQ(mmu.access(1, 0, 1).frame, 0);
    CHECK_EQ(mmu.access(2, 0, 2).frame, 1);
    CHECK_EQ(mmu.access(1, 1, 3).frame, 2);
    CHECK_EQ(mmu.access(2, 1, 4).frame, 3);
    const FrameTable& frames = mmu.frames();
    CHECK_EQ(frames[0].pid, 1);
    CHECK_EQ(frames[0].page, 0);
    CHECK_EQ(frames[1].pid, 2);
    CHECK_EQ(frames[1].page, 1);
    CHECK_EQ(frames[2].pid, 1);
    CHECK_EQ(frames[3].pid, 2);
    CHECK(frames[4].isFree());
    CHECK_EQ(mmu.usedFrames(), 4);
    checkConsistency(mmu, {1, 2});
}

TEST_CASE("Reemplazo local: un proceso con la cuota llena solo expulsa páginas propias") {
    MemoryManager mmu(1);
    mmu.registerProcess(1, 40, std::vector<int>{0, 1, 2, 3, 4, 0});  // 5 páginas
    mmu.registerProcess(2, 16, std::vector<int>{0, 1});
    mmu.access(2, 0, 1);  // PID 2: marcos 0 y 1
    mmu.access(2, 1, 2);
    std::vector<MemoryEvent> events;
    for (long i = 0; i < 6; ++i) events.push_back(mmu.access(1, i, 3 + i));

    for (const MemoryEvent& event : events) {
        if (event.isReplacement()) CHECK_EQ(event.victimPid, 1);  // nunca le quita un marco al PID 2
    }
    // El PID 2 conserva sus dos páginas en los mismos marcos.
    CHECK(mmu.find(2)->pageTable.entry(0).present);
    CHECK(mmu.find(2)->pageTable.entry(1).present);
    CHECK_EQ(mmu.find(2)->pageTable.entry(0).frame, 0);
    CHECK_EQ(mmu.find(2)->pageTable.entry(1).frame, 1);
    CHECK_EQ(mmu.find(1)->pageTable.residentCount(), 3);
    CHECK_EQ(mmu.usedFrames(), 5);  // 2 + 3, con 3 marcos todavía FREE
    CHECK(victims(events) == (std::vector<int>{0, 1, 2}));
    checkConsistency(mmu, {1, 2});
}

TEST_CASE("Multiprogramación: al alternar procesos cada uno conserva sus marcos") {
    MemoryManager mmu(1);
    mmu.registerProcess(1, 32, std::vector<int>{0, 1, 0, 1});
    mmu.registerProcess(2, 16, std::vector<int>{0, 1, 0, 1});
    // Round Robin con quantum 2: P1 P1 | P2 P2 | P1 P1 | P2 P2.
    mmu.access(1, 0, 1);
    mmu.access(1, 1, 2);
    mmu.access(2, 0, 3);
    mmu.access(2, 1, 4);
    // Al volver a la CPU, las páginas de cada proceso siguen en RAM: todo son aciertos.
    CHECK(mmu.access(1, 2, 5).outcome == AccessOutcome::Hit);
    CHECK(mmu.access(1, 3, 6).outcome == AccessOutcome::Hit);
    CHECK(mmu.access(2, 2, 7).outcome == AccessOutcome::Hit);
    CHECK(mmu.access(2, 3, 8).outcome == AccessOutcome::Hit);
    CHECK_EQ(mmu.stats().faults, 4L);
    CHECK_EQ(mmu.stats().hits, 4L);
    CHECK_EQ(mmu.find(1)->hits, 2L);  // contadores por proceso
    CHECK_EQ(mmu.find(1)->faults, 2L);
    CHECK_EQ(mmu.find(2)->hits, 2L);
    checkConsistency(mmu, {1, 2});
}

TEST_CASE("Liberación: al terminar un proceso sus marcos vuelven a FREE y se reutilizan") {
    MemoryManager mmu(1);
    mmu.registerProcess(1, 24, std::vector<int>{0, 1, 2});
    mmu.registerProcess(2, 16, std::vector<int>{0, 1});
    runAll(mmu, 1, 1);  // marcos 0, 1, 2
    mmu.access(2, 0, 4);  // marco 3
    CHECK_EQ(mmu.usedFrames(), 4);

    CHECK_EQ(mmu.release(1), 3);
    CHECK_EQ(mmu.usedFrames(), 1);
    CHECK(mmu.frames()[0].isFree());
    CHECK(mmu.frames()[1].isFree());
    CHECK(mmu.frames()[2].isFree());
    CHECK_EQ(mmu.frames()[3].pid, 2);  // el otro proceso no se ve afectado
    for (const PageTableEntry& entry : mmu.find(1)->pageTable.entries()) CHECK(!entry.present);
    CHECK_EQ(mmu.find(1)->pageTable.residentCount(), 0);
    CHECK_EQ(mmu.find(1)->references.size(), static_cast<std::size_t>(3));  // la entrada se conserva
    CHECK_EQ(mmu.release(1), 0);  // liberar dos veces es inofensivo

    CHECK_EQ(mmu.access(2, 1, 5).frame, 0);  // el marco liberado se vuelve a usar
    CHECK_EQ(mmu.release(2), 2);
    CHECK_EQ(mmu.usedFrames(), 0);  // los 8 marcos vuelven a FREE
    checkConsistency(mmu, {1, 2});
}

TEST_CASE("FIFO y LRU eligen víctimas distintas con la misma secuencia") {
    // Con [0, 1, 2, 0, 1, 3, 0]: en el tick 6 FIFO saca la 0 (la más antigua) y
    // LRU saca la 2 (la 0 y la 1 se acaban de usar).
    const std::vector<int> refs = {0, 1, 2, 0, 1, 3, 0};
    MemoryManager fifo(1);
    fifo.registerProcess(1, 32, refs);
    const std::vector<MemoryEvent> fifoEvents = runAll(fifo, 1);
    CHECK(victims(fifoEvents) == (std::vector<int>{0, 1}));  // el tick 7 vuelve a fallar con la 0
    CHECK_EQ(fifo.stats().faults, 5L);

    MemoryManager lru(1);
    lru.setPolicy(ReplacementKind::LRU);
    lru.registerProcess(1, 32, refs);
    const std::vector<MemoryEvent> lruEvents = runAll(lru, 1);
    CHECK(victims(lruEvents) == (std::vector<int>{2}));
    CHECK(lruEvents[6].outcome == AccessOutcome::Hit);  // con LRU la 0 seguía en RAM
    CHECK_EQ(lru.stats().faults, 4L);
}

TEST_CASE("set_repl en caliente: el último uso se anota también con FIFO activo") {
    MemoryManager mmu(1);
    mmu.registerProcess(1, 32, std::vector<int>{0, 1, 2, 0, 3, 1});
    for (long i = 0; i < 4; ++i) mmu.access(1, i, i + 1);  // FIFO: carga 0, 1, 2 y acierta la 0
    mmu.setPolicy(ReplacementKind::LRU);                   // cambio con el proceso a medio ejecutar
    const MemoryEvent replaced = mmu.access(1, 4, 5);
    CHECK(replaced.algorithm == ReplacementKind::LRU);
    CHECK_EQ(replaced.victimPage, 1);  // LRU usa el acierto del tick 4, hecho bajo FIFO
    mmu.setPolicy(ReplacementKind::FIFO);
    const MemoryEvent second = mmu.access(1, 5, 6);
    CHECK(second.algorithm == ReplacementKind::FIFO);
    CHECK_EQ(second.victimPage, 0);    // FIFO vuelve a mirar el tick de carga
}

// ------------------------------------------------------------------- RAM llena

TEST_CASE("RAM llena: un proceso por debajo de su cuota cede una página propia") {
    MemoryManager mmu(1);
    mmu.registerProcess(1, 24, std::vector<int>{0, 1, 2});
    mmu.registerProcess(2, 24, std::vector<int>{0, 1, 2});
    mmu.registerProcess(3, 32, std::vector<int>{0, 1, 2, 3});
    runAll(mmu, 1, 1);  // marcos 0-2
    runAll(mmu, 2, 4);  // marcos 3-5
    CHECK_EQ(mmu.access(3, 0, 7).frame, 6);
    CHECK_EQ(mmu.access(3, 1, 8).frame, 7);
    CHECK_EQ(mmu.usedFrames(), 8);  // 3 + 3 + 2: no queda ningún marco FREE

    // El PID 3 tiene 2 marcos (menos de 3) pero la RAM está llena: reemplazo local.
    const MemoryEvent event = mmu.access(3, 2, 9);
    CHECK(event.outcome == AccessOutcome::Replaced);
    CHECK(event.cause == ReplacementCause::RamFull);
    CHECK_EQ(event.victimPid, 3);
    CHECK_EQ(event.victimPage, 0);  // FIFO entre sus dos páginas
    CHECK_EQ(event.frame, 6);
    CHECK_EQ(mmu.find(3)->pageTable.residentCount(), 2);
    CHECK_EQ(mmu.find(1)->pageTable.residentCount(), 3);  // los demás no pierden nada
    CHECK_EQ(mmu.find(2)->pageTable.residentCount(), 3);
    checkConsistency(mmu, {1, 2, 3});
}

TEST_CASE("RAM llena: sin páginas propias, el algoritmo se aplica a toda la RAM") {
    MemoryManager fifo(1);
    fifo.registerProcess(1, 24, std::vector<int>{0, 1, 2});
    fifo.registerProcess(2, 24, std::vector<int>{0, 1, 2});
    fifo.registerProcess(3, 16, std::vector<int>{0, 1});
    fifo.registerProcess(4, 16, std::vector<int>{1, 0});
    runAll(fifo, 1, 1);
    runAll(fifo, 2, 4);
    runAll(fifo, 3, 7);
    CHECK_EQ(fifo.usedFrames(), 8);

    // El PID 4 no tiene ninguna página en RAM y no hay marcos FREE. FIFO sobre
    // toda la RAM: la página más antigua es la 0 del PID 1 (tick 1, marco 0).
    const MemoryEvent event = fifo.access(4, 0, 9);
    CHECK(event.outcome == AccessOutcome::Replaced);
    CHECK(event.cause == ReplacementCause::RamFullGlobal);
    CHECK_EQ(event.victimPid, 1);
    CHECK_EQ(event.victimPage, 0);
    CHECK_EQ(event.frame, 0);
    CHECK(!fifo.find(1)->pageTable.entry(0).present);
    CHECK_EQ(fifo.find(1)->pageTable.residentCount(), 2);
    CHECK_EQ(fifo.frames()[0].pid, 4);
    // Su siguiente fallo ya tiene una página propia que ceder: vuelve a ser local.
    const MemoryEvent next = fifo.access(4, 1, 10);
    CHECK(next.cause == ReplacementCause::RamFull);
    CHECK_EQ(next.victimPid, 4);
    checkConsistency(fifo, {1, 2, 3, 4});

    // Con LRU la víctima global es la página de uso más antiguo.
    MemoryManager lru(1);
    lru.setPolicy(ReplacementKind::LRU);
    lru.registerProcess(1, 24, std::vector<int>{0, 1, 2, 0});
    lru.registerProcess(2, 24, std::vector<int>{0, 1, 2});
    lru.registerProcess(3, 16, std::vector<int>{0, 1});
    lru.registerProcess(4, 16, std::vector<int>{0});
    runAll(lru, 1, 1);  // la página 0 del PID 1 se vuelve a usar en el tick 4
    runAll(lru, 2, 5);
    runAll(lru, 3, 8);
    const MemoryEvent lruEvent = lru.access(4, 0, 10);
    CHECK(lruEvent.cause == ReplacementCause::RamFullGlobal);
    CHECK_EQ(lruEvent.victimPid, 1);
    CHECK_EQ(lruEvent.victimPage, 1);  // último uso en el tick 2: la más antigua de toda la RAM
    checkConsistency(lru, {1, 2, 3, 4});
}

// --------------------------------------------------------------------- robustez

TEST_CASE("Acceso inválido: PID sin registrar o índice fuera de la secuencia") {
    MemoryManager mmu(1);
    mmu.registerProcess(1, 16, std::vector<int>{0, 1});
    const auto outOfRange = [&](int pid, long index) {
        try {
            mmu.access(pid, index, 1);
        } catch (const std::out_of_range&) {
            return true;
        }
        return false;
    };
    CHECK(outOfRange(7, 0));   // PID desconocido
    CHECK(outOfRange(1, 2));   // el proceso solo tiene 2 referencias
    CHECK(outOfRange(1, -1));
    CHECK_EQ(mmu.stats().references, 0L);  // un acceso rechazado no cuenta ni ocupa marcos
    CHECK_EQ(mmu.usedFrames(), 0);
    CHECK(mmu.events().empty());
}

TEST_CASE("Historial: guarda cada referencia en orden y descarta las más antiguas") {
    MemoryManager mmu(1);
    mmu.registerProcess(1, 16, kMaxBurstTicks);
    const long total = static_cast<long>(kEventLogCapacity) + 25;
    for (long i = 0; i < total; ++i) mmu.access(1, i, i + 1);
    CHECK_EQ(mmu.events().size(), kEventLogCapacity);
    CHECK_EQ(mmu.droppedEvents(), 25L);
    CHECK_EQ(mmu.events().front().tick, 26L);  // los 25 primeros se descartaron
    CHECK_EQ(mmu.events().back().tick, total);
    CHECK_EQ(mmu.stats().references, total);   // los contadores sí cuentan todo
}

TEST_CASE("Invariantes: miles de referencias aleatorias de 6 procesos, con FIFO y con LRU") {
    for (ReplacementKind policy : {ReplacementKind::FIFO, ReplacementKind::LRU}) {
        MemoryManager mmu(2026);
        mmu.setPolicy(policy);
        const std::vector<int> pids = {1, 2, 3, 4, 5, 6};
        const int sizes[] = {8, 16, 24, 32, 40, 64};
        const long burst = 400;
        for (std::size_t i = 0; i < pids.size(); ++i) mmu.registerProcess(pids[i], sizes[i], burst);

        std::mt19937 order(7);
        std::vector<long> progress(pids.size(), 0);
        long tick = 1;
        for (int step = 0; step < 2400; ++step) {
            const std::size_t who = order() % pids.size();  // planificación arbitraria
            if (progress[who] >= burst) continue;
            const MemoryEvent event = mmu.access(pids[who], progress[who]++, tick++);
            // La página pedida queda siempre en RAM, en el marco que dice el evento.
            const PageTableEntry& entry = mmu.find(pids[who])->pageTable.entry(event.page);
            CHECK(entry.present);
            CHECK_EQ(entry.frame, event.frame);
            CHECK_EQ(entry.lastUseTick, event.tick);
            // El reemplazo solo sale del propio proceso salvo que no tenga páginas en RAM.
            if (event.isReplacement() && event.cause != ReplacementCause::RamFullGlobal) {
                CHECK_EQ(event.victimPid, event.pid);
            }
        }
        checkConsistency(mmu, pids);
        for (int pid : pids) mmu.release(pid);
        CHECK_EQ(mmu.usedFrames(), 0);
    }
}
