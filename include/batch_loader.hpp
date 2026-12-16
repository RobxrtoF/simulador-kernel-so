/**
 * @file batch_loader.hpp
 * @brief Parser de archivos de traza (workload) para la carga por lotes (`load`).
 *
 * Formato (Fase II): una línea por proceso, cinco campos separados por coma.
 * @code
 *   # NOMBRE, BURST, PRIORIDAD, ARRIVAL, TAM_KB
 *   Job_Alpha, 6, 1, 0, 40
 *   Job_Beta, 4, 2, 1, 24
 * @endcode
 * - TAM_KB es el tamaño del proceso en KB; con él la MMU calcula sus páginas.
 * - Se ignoran las líneas vacías, las que empiezan con '#' y una cabecera sin '#'.
 * - Se toleran espacios alrededor de los campos, fines de línea de Windows (\r\n)
 *   y la marca BOM de UTF-8 (archivos creados con el Bloc de notas).
 * - El archivo completo se valida ANTES de crear procesos: si hay un solo error
 *   no se carga nada y se informan todos los errores con su número de línea.
 */
#ifndef SIM_BATCH_LOADER_HPP
#define SIM_BATCH_LOADER_HPP

#include <iosfwd>
#include <string>
#include <vector>

namespace sim {

/// Un proceso descrito en el archivo de traza (ya validado).
struct ProcessSpec {
    std::string name;  ///< NOMBRE
    long burst;        ///< BURST_TIME (1..kMaxBurstTicks)
    int priority;      ///< PRIORIDAD (1..5)
    long arrival;      ///< ARRIVAL_TIME (>= 0), relativo al instante de la carga
    int sizeKb;        ///< TAM_KB (1..kMaxProcessSizeKb): tamaño del proceso
    int line;          ///< Línea del archivo donde aparece
};

/// Resultado de leer y validar un archivo de traza.
struct LoadResult {
    bool fileOpened = false;            ///< false si el archivo no existe o no se pudo abrir.
    std::vector<ProcessSpec> processes; ///< Procesos válidos, en el orden del archivo.
    std::vector<std::string> errors;    ///< Errores encontrados (con número de línea).

    /// true si el archivo se leyó completo, sin errores y con al menos un proceso.
    bool ok() const { return fileOpened && errors.empty(); }
};

/// Columnas del archivo de traza, tal como se muestran en los mensajes de error.
constexpr const char* kWorkloadColumns = "NOMBRE, BURST_TIME, PRIORIDAD, ARRIVAL_TIME, TAM_KB";

/// Carpeta del repositorio donde se guardan las trazas de ejemplo.
constexpr const char* kWorkloadsDir = "workloads";

/**
 * @brief Ruta que debe usar `load` para `path`.
 *
 * Si `path` existe se usa tal cual. Si no existe y es un nombre simple (sin
 * '/'), se busca también en `searchDir`: así `load prueba_mem.txt`, escrito
 * como en el Escenario 2 del enunciado, encuentra `workloads/prueba_mem.txt`.
 * Si tampoco está allí, devuelve `path` sin cambios para que el error informe
 * la ruta que escribió el usuario.
 */
std::string resolveWorkloadPath(const std::string& path, const std::string& searchDir = kWorkloadsDir);

/// Verifica que `path` exista y sea un archivo regular, lo lee y valida su formato.
LoadResult parseWorkloadFile(const std::string& path);

/// Valida el contenido de una traza ya abierta (útil para pruebas).
LoadResult parseWorkload(std::istream& in);

}  // namespace sim

#endif  // SIM_BATCH_LOADER_HPP
