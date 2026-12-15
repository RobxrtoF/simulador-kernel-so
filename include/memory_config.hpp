/**
 * @file memory_config.hpp
 * @brief Parámetros fijos de la arquitectura de memoria (Fase II, sección 4.1).
 *
 * La arquitectura de la memoria viene «de fábrica»: no hay comandos para
 * configurarla. Todo el subsistema de memoria (MMU) lee estos valores de aquí,
 * de modo que cambiar el tamaño de la RAM o de la página es tocar una sola línea.
 *
 * | Parámetro                      | Valor     | Consecuencia                         |
 * |--------------------------------|-----------|--------------------------------------|
 * | Capacidad total de RAM         | 64 KB     | Memoria principal simulada           |
 * | Tamaño de página / marco       | 8 KB      | 64 / 8 = 8 marcos físicos (0 al 7)   |
 * | Conjunto residente por proceso | 3 marcos  | Tope de marcos que ocupa un proceso  |
 */
#ifndef SIM_MEMORY_CONFIG_HPP
#define SIM_MEMORY_CONFIG_HPP

namespace sim {

/// Capacidad total de la memoria principal simulada (KB).
constexpr int kRamSizeKb = 64;
/// Tamaño de una página lógica y de un marco físico (KB).
constexpr int kPageSizeKb = 8;
/// Cantidad de marcos físicos de la RAM: 64 / 8 = 8, numerados del 0 al 7.
constexpr int kFrameCount = kRamSizeKb / kPageSizeKb;
/// Conjunto residente: máximo de marcos que un mismo proceso ocupa a la vez.
constexpr int kResidentSetLimit = 3;

/**
 * @brief Tamaño máximo de un proceso (KB): 1024 KB = 128 páginas lógicas.
 *
 * El enunciado solo exige tam_kb > 0 y, con paginación bajo demanda, un proceso
 * puede ser más grande que la RAM. El tope evita que un valor absurdo
 * (por ejemplo 2147483647 KB) pida una tabla de páginas de millones de entradas.
 */
constexpr int kMaxProcessSizeKb = 1024;

/**
 * @brief Ráfaga máxima de un proceso (ticks).
 *
 * La secuencia de referencias guarda un elemento por cada tick de ráfaga, así
 * que una ráfaga gigantesca agotaría la memoria real del simulador.
 */
constexpr long kMaxBurstTicks = 100000;

/**
 * @brief Tamaño que se asume cuando el código crea un proceso sin indicarlo: una página.
 *
 * La shell y los archivos de traza SIEMPRE exigen tam_kb. Este valor solo lo
 * usan las pruebas de planificación, a las que no les interesa la memoria.
 */
constexpr int kDefaultProcessSizeKb = kPageSizeKb;

/// true si `sizeKb` es un tamaño de proceso aceptable (1 .. kMaxProcessSizeKb).
constexpr bool isValidProcessSize(long sizeKb) { return sizeKb >= 1 && sizeKb <= kMaxProcessSizeKb; }
/// true si `burst` es una ráfaga aceptable (1 .. kMaxBurstTicks).
constexpr bool isValidBurst(long burst) { return burst >= 1 && burst <= kMaxBurstTicks; }

/// Marco «ninguno»: la página no está cargada en RAM.
constexpr int kNoFrame = -1;
/// Página «ninguna»: el marco no contiene nada.
constexpr int kNoPage = -1;
/// Tick «nunca»: la página todavía no se ha cargado ni usado.
constexpr long kNoTick = -1;
/// Dueño de un marco libre. Los PID válidos empiezan en 1, así que 0 significa FREE.
constexpr int kNoOwner = 0;

/**
 * @brief Páginas lógicas de un proceso de `sizeKb` KB.
 *
 * Es la fórmula del enunciado, total_paginas = ceil(tam_kb / 8.0), escrita con
 * enteros: sumar (tamaño de página − 1) antes de dividir redondea hacia arriba.
 * Ejemplos: 32 KB → 4 páginas, 40 KB → 5, 33 KB → 5, 1 KB → 1.
 */
constexpr int pagesForSize(int sizeKb) { return (sizeKb + kPageSizeKb - 1) / kPageSizeKb; }

}  // namespace sim

#endif  // SIM_MEMORY_CONFIG_HPP
