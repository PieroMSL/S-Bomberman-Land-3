# Bomberman Land 3: análisis inicial y ruta de trabajo

## Resultado comprobado sobre esta ISO

Archivo: `BombermanLand3JPN.iso`, 1,495,891,968 bytes, volumen ISO9660 `BOMBERMAN_LAND_3`.

SHA-256: `1376e7fce2503672af1cb02a081167ba08b39d5096aa8d0d088b7146c5214467`.

La denominación observada del volumen es Bomberman Land 3. No se dedujo la estructura a partir del nombre de una descarga.

- Extracción realizada: 128 archivos del árbol primario ISO9660; manifiesto con LBA, tamaño y SHA-256 por archivo.
- `SYSTEM.CNF`: `BOOT2 = cdrom0:\SLPM_626.43;1`, `VER = 1.02`, `VMODE = NTSC`. Esta versión pertenece a SYSTEM.CNF; no demuestra por sí sola una revisión comercial.
- `SLPM_626.43`: ELF32 little-endian, máquina MIPS, 2,334,672 bytes, entrada `0x00100008`. SHA-256 `ed849b414055ce33160c4f0d21a0ec2c5d5438585a93f667ae19e33c2f2516ac`.
- `BATTLES.ELF`: segundo ELF de 4,064,208 bytes, también entrada `0x00100008`. Contiene cadenas identificadoras de RenderWare, secciones VU y `.mdebug.eabi64`. No se han recuperado tipos desde esa sección.
- Ambos ELF carecen de entradas de símbolos recuperables por el lector de tablas ELF incluido. El principal conserva nombres `.symtab`/`.strtab`, pero sus nombres no implican símbolos útiles.
- `OVL/*.BIN`: 21 archivos con cabecera `MWo3`. Su formato de carga y posibles relocaciones siguen pendientes.
- 47 contenedores `.MRG`: 46 `MGFD0131` y `IRX.MRG` con `MGFD0100`. Se validaron y extrajeron sus 3,152 entradas de primer nivel. Algunos miembros son otros contenedores; no se afirma extracción recursiva completa.
- `MSG.MGC`: CP932 válido, 198 líneas y 197 registros con clave/tabulación. Incluye secuencias literales `\n`. Hay mensajes de béisbol: deben asociarse con pantallas reales antes de etiquetar su alcance.
- Fuentes `DFPOP1W9.18G` y `.24G`: `MFFN0100`, 379 y 383 glifos; 18×18 y 24×24; 162 y 288 bytes por glifo. Son imágenes lineales de 4 bpp. El atlas de 18×18 se verificó visualmente: nibble alto primero.
- `FONT.MRG` contiene `font.tm2`; las fuentes MFFN constituyen otra ruta de renderizado que también hay que investigar.
- Hay TIM2 en archivos `.TM2` y embebidos en `.MRG`; muchos miembros de menú se llaman `.t2c`, `.map` y `.lbn`.
- Seis `CDDATA*.DIG` suman cientos de MB. No contienen firmas TIM2/ELF encontradas por el inventario, pero esto no demuestra ausencia de gráficos o código comprimido.
- `CDROM.MAP` es texto con una tabla C de sectores. Conservar LBA evita romper tanto esa tabla como posibles copias compiladas.
- `DUMMYFILE.DAT` ocupa 900,000,000 bytes. No se ha demostrado su función ni que pueda eliminarse.

Informes en `reports/`: `iso_manifest.json`, `inventory.json`, `probe.json`, catálogos y atlas.
Los JSONL del escáner contienen candidatos: 730 en el principal, 364 en BATTLES y 618 en overlays. El principal tiene 471 candidatos con coincidencias de punteros. Estos números no son un inventario de diálogos confirmados.

## 1. Entorno y extracción

Los scripts entregados necesitan Python 3.11 o posterior y usan solo biblioteca estándar. Se ejecutaron con Python 3.14.7.

Desde PowerShell:

```powershell
Set-Location 'D:\Proyectos Bot\REAreverse_engineer_anything\S Bomberman Land 3'
$rtk = 'C:\Users\Admin\.local\bin\rtk.exe'

# Ya ejecutado. Para repetir, usa otro destino vacío.
& $rtk proxy python tools/ps2tool.py extract BombermanLand3JPN.iso work/original reports/iso_manifest.json
& $rtk proxy python tools/ps2tool.py inventory work/original reports/inventory.json
& $rtk proxy python tools/mrgtool.py extract-tree work/original work/containers
```

Equivalente Bash, sin RTK para un entorno donde no esté instalado:

```bash
python3 tools/ps2tool.py extract BombermanLand3JPN.iso work/original reports/iso_manifest.json
python3 tools/ps2tool.py inventory work/original reports/inventory.json
```

`extract` valida sectores de 2048 bytes, registros y límites. Rechaza atributos extendidos, interleaving y multi-extent. Lee el árbol primario ISO9660: no pretende interpretar sesiones alternativas, archivos ocultos fuera del sistema de archivos ni otro árbol UDF. La ISO original queda intacta. Los destinos nuevos evitan mezclar ejecuciones.

No clasifiques archivos solo por extensión. Combina cabecera, tamaños, tabla interna y referencias del ejecutable:

| Firma o archivo | Interpretación y siguiente paso |
|---|---|
| `7F 45 4C 46` | ELF; distinguir EE de módulos IOP por contexto y metadatos |
| `MGFD0131`, `MGFD0100` | Contenedores de esta copia, tabla de entradas validada |
| `TIM2` | Texturas; validar cada imagen y su tamaño antes de extraer |
| `MFFN0100` | Fuentes bitmap; estructura descrita abajo |
| `MWo3` | Overlays candidatos; reconstruir su cargador |
| `.DIG` | Formato aún desconocido; seguir función que lo lee |
| `.DFF` | Hay huellas compatibles con RenderWare; comprobar chunks, no asumir geometría universal |

Registro MRG observado: cabecera de 16 bytes, cantidad `u32le` en +8, campo de alineación en +12; registros de 32 bytes. Cada registro contiene nombre de 16 bytes, offset absoluto `u32le`, tamaño almacenado, campo desconocido y tamaño útil candidato. El último campo es cero en varios miembros de IRX.MRG. Los scripts conservan todos los campos y extraen el slot completo con relleno. No llaman “compresión” a diferencias causadas por alineación.

## 2. Ghidra, IDA y ejecución observada

### Importación correcta

1. Instala Ghidra con el JDK que requiera esa distribución.
2. Instala una compilación compatible de [Ghidra Emotion Engine: Reloaded](https://github.com/chaoticgd/ghidra-emotionengine-reloaded). Reinicia Ghidra.
3. Crea un proyecto e importa `work/original/SLPM_626.43` como **ELF**, no como binario plano.
4. Selecciona lenguaje `r5900:LE:32:default`, compilador `default`. Está declarado en el [archivo de lenguajes del proyecto](https://github.com/chaoticgd/ghidra-emotionengine-reloaded/blob/main/data/languages/emotionengine.ldefs).
5. Comprueba entrada `0x00100008`. El primer segmento cargado empieza en RAM `0x00100000`, desde offset de archivo `0x300`.
6. Activa análisis R5900, referencias constantes y recuperación de funciones. Revisa instrucciones sin decodificar y límites de función antes de confiar en pseudocódigo.
7. Importa `BATTLES.ELF` como otro programa. No mezcles sus direcciones con las del principal. Inspecciona `.mdebug.eabi64` y ejecuta los analizadores compatibles si realmente contiene información recuperable.
8. Revisa segmentos del principal: varios PT_LOAD sin bytes de archivo comparten `0x003B8180`. Es consistente con regiones reutilizadas, pero no prueba por sí solo cómo funcionan los overlays. No concatenes sus tamaños como memoria permanente.

La extensión añade instrucciones EE y analiza algunas secciones de depuración; eso no garantiza recuperar cada función. Sus instrucciones también sugieren desactivar `Decompiler Parameter ID` si causa fallos y usar el demangler antiguo cuando corresponda.

En IDA, usa cargador ELF, little-endian y procesador R5900 (`r5900l`) si tu instalación lo ofrece. Si solo tienes MIPS genérico, las extensiones MMI/VU pueden quedar mal interpretadas. Comprueba instrucciones conocidas; no bases un puerto en ese desensamblado parcial. Aquí no se ejecutó IDA ni se verificó una instalación suya.

REA identificó el archivo y su hash, pero no pudo analizar funciones: Ghidra/JDK no están configurados y la ruta Windows del proveedor rechaza ELF MIPS. Los adaptadores IDA/Hopper/Kuna disponibles tampoco admiten este caso. Esto limita REA en esta sesión; no significa que Ghidra directo sea incapaz de analizar PS2. No se modificó configuración del equipo.

### Script entregado

Añade `tools/ghidra` a Script Manager y ejecuta `FindPS2Candidates.py` después del análisis. Usa el proveedor Jython de Ghidra; no es un script Python autónomo.

También puedes usar headless, adaptando la instalación:

```powershell
& 'C:\Tools\ghidra\support\analyzeHeadless.bat' `
  "$PWD\work\ghidra" BombermanLand3 `
  -import "$PWD\work\original\SLPM_626.43" `
  -processor 'r5900:LE:32:default' -cspec default `
  -scriptPath "$PWD\tools\ghidra" `
  -postScript FindPS2Candidates.py "$PWD\reports\ghidra_main.json"
```

El directorio padre del proyecto debe existir. El script exporta funciones que referencian cadenas relevantes, nombres reconocibles, referencias a registros hardware y bucles con saltos hacia atrás. Ordena candidatos de bucle por llamadas directas; limita la lista a 100. Un descompresor también tiene bucles: la clasificación necesita pruebas dinámicas. Referencias indirectas, constantes no resueltas y funciones no descubiertas quedan fuera.

### Cómo confirmar loop, render e input

1. Arranca la ISO original en PCSX2 con tu BIOS y registra versión, configuración y pasos reproducibles.
2. Abre el [depurador oficial](https://pcsx2.net/docs/advanced/debugger/), vista R5900. R3000 corresponde al IOP, no al EE.
3. Sigue entrada, inicialización de heaps, carga de módulos, creación de hilos y bucle de actualización.
4. Para input, localiza llamadas candidatas `scePadRead`/`padRead` o la ruta SIF/RPC. Registra buffer y dirección del retorno. Pulsa un único botón y compara datos/consumidores.
5. Para render, sigue sincronización de cuadro, envío de paquetes GIF/DMA, escrituras GS y, en BATTLES, cadenas RenderWare. Una escritura aislada puede pertenecer a inicialización.
6. Para loop, comprueba repetición por cuadro y llamadas a input, actualización y render. Puede existir en varios hilos.
7. Para texto, coloca un watchpoint de lectura sobre un buffer de cadena ya cargado. Captura PC, argumentos, fuente, índice de glifo, avance horizontal y UV.
8. Para overlays, detén el juego antes/después de cargar un minijuego. Compara RAM y analiza el cargador de `OVL/*.BIN`. Determina cabecera, destino, código, datos, BSS y relocaciones. Importa cada overlay con identidad propia; direcciones reutilizadas no son la misma función.
9. Guarda arranques en frío además de savestates. Un savestate antiguo puede ocultar problemas de carga de archivos modificados.

## 3. Viabilidad del puerto nativo

Tres entregables distintos:

- **Decompilación:** C/C++ legible y reconstrucción de estructuras y comportamiento. Pseudocódigo no recupera nombres, comentarios ni el código fuente original.
- **Recompilación estática:** traducción de instrucciones a C++ más runtime PS2. Puede conservar hardware emulado y no producir una arquitectura moderna de juego.
- **Port a un motor/API moderno:** reconstrucción adicional de renderer, recursos, audio, input y servicios. No sale automáticamente de Ghidra.

[PS2Recomp](https://github.com/ran-j/PS2Recomp) es una opción experimental real. Su flujo actual recomienda exportar funciones desde Ghidra con `ps2xRecomp/tools/ghidra/ExportPS2Functions.java`, conservar TOML/CSV y ejecutar el recompilador con ese TOML. El nombre/ruta del ejecutable depende de cómo se compile; el README muestra `ps2_recomp config.toml`. No se descargó ni compiló aquí. El runtime declara hardware parcial y rendimiento limitado en GS/VU; no hay evidencia de compatibilidad con esta copia.

Prueba de viabilidad:

1. Fija hash del ELF y del disco; conserva mapa de funciones y perfiles de herramientas.
2. Empieza por funciones puras: parser de un recurso, cálculo de puntuación o movimiento simple. Compara entradas y salidas con PCSX2.
3. Define RAM invitada y despacho de funciones por direcciones. No conviertas direcciones PS2 directamente en punteros x86_64.
4. Implementa servicios mínimos: archivos, hilos/semaforización, temporizadores, SIF/RPC, módulos IOP y audio. Decide explícitamente HLE o ejecución de IRX.
5. Lleva el arranque hasta una pantalla estable. Un salto que llega al logo no prueba un juego funcional.
6. Resuelve carga de overlays y cambios de ELF antes de abordar todos los minijuegos.
7. Mantén GS/VU compatibles inicialmente o reimplementa un subconjunto demostrado del renderer. Después plantea un backend moderno y conversión de recursos.
8. Valida un minijuego completo, pausa, guardado/carga, audio e input. Amplía solo después.

Retos que bloquean una traducción directa MIPS/x86_64:

| Área | Tratamiento necesario |
|---|---|
| GPR y MMI | Operaciones R5900 de 64/128 bits, empaquetado, saturación y registros especiales |
| Saltos | Delay slots y branch-likely; el slot anulado no debe ejecutarse |
| Aritmética | Extensiones de signo, desbordamiento modular y precisión flotante; evitar UB de C++ |
| Memoria | Endianness, accesos no alineados, MMIO y direcciones invitadas de 32 bits |
| VU0/VU1 | Microprogramas, registros vectoriales, pipelines y sincronización |
| GS/GIF/VIF/DMA | Interpretar paquetes y transferencias; no basta convertir llamadas gráficas |
| IOP/SPU2 | RPC, módulos, streaming y sincronización de audio |
| Overlays | Identificar código por región y generación de carga, resolver llamadas indirectas |
| Tiempo | VBlank, hilos, interrupciones y esperas; no sustituir todo por un sleep fijo |
| RenderWare | Las cadenas de BATTLES identifican una dependencia; no suministran su código ni un renderer portátil |

Ejemplo educativo de semántica de la parte baja de `ADDIU`, no runtime R5900 completo:

```cpp
#include <bit>
#include <cstdint>

std::uint64_t addiu_low64(std::uint64_t source, std::int16_t immediate) {
    const auto sum = static_cast<std::uint32_t>(source)
                   + static_cast<std::uint32_t>(static_cast<std::int32_t>(immediate));
    const auto signed32 = std::bit_cast<std::int32_t>(sum);
    return static_cast<std::uint64_t>(static_cast<std::int64_t>(signed32));
}
```

Este ejemplo C++20 hace suma modular de 32 bits y extensión de signo a 64 bits. No decide el estado de la parte alta del registro de 128 bits, excepciones, PC ni delay slots. El traductor necesita modelarlos por separado.

## 4. Texto, tablas y punteros

Empieza por CP932: el archivo MGC completo decodifica estrictamente y existen frases legibles en el ELF. CP932 y Shift-JIS no son idénticos para todos los caracteres. Conserva bytes originales para cada cadena.

```powershell
& $rtk proxy python tools/ps2tool.py scan work/original/SLPM_626.43 reports/main_candidates.jsonl --mode elf
& $rtk proxy python tools/ps2tool.py scan work/original/BATTLES.ELF reports/battle_candidates.jsonl --mode elf
& $rtk proxy python tools/ps2tool.py scan work/original/OVL reports/overlay_candidates.jsonl
& $rtk proxy python tools/ps2tool.py scan work/original/MSG.MGC reports/msg_candidates.jsonl
```

El escáner valida secuencias candidatas CP932 y exige cuatro caracteres japoneses por defecto. Puede perder cadenas cortas, kana de media anchura sin kanji/hiragana, textos con códigos intercalados o frases concatenadas. También puede reconocer basura binaria. Cambia `--min-japanese` al investigar y revisa contexto.

Modos de puntero:

- `--mode elf`: transforma offset de cada cadena a VA usando el PT_LOAD que contiene sus bytes. Busca coincidencias de `u32` alineadas.
- `--mode relative --origin 0x100`: busca `offset_cadena - 0x100`, útil cuando el origen conocido de una sección es 0x100.
- `--mode base --base 0x300000`: busca `offset_cadena + 0x300000`, solo si esa relación de carga está confirmada.
- `--endian big`, `--alignment 1` o `2`: hipótesis alternativas para datos empaquetados.

Ejemplo real del principal: cadena en offset `0x231C60`, posible puntero almacenado en offset `0x231D48`. Su VA es:

```text
0x00100000 + (0x00231C60 - 0x00000300) = 0x00331960
```

No sumes una base fija a cualquier offset de ELF. Otros segmentos tienen otras relaciones. Estas coincidencias no prueban una tabla: revisa entradas contiguas, rangos, número de elementos y, finalmente, el código consumidor. Punteros compuestos `lui/addiu`, relativos al PC, de 16 bits, sectores, tablas comprimidas o cadenas que se copian a un heap necesitan otro análisis. Los pointers del overlay no quedan resueltos por `--mode relative` automáticamente.

Para una codificación propia:

1. Encuentra una frase visible, preferiblemente corta y repetida. Usa caracteres repetidos como huella.
2. Prueba CP932, UTF-16LE y formatos de 8/16 bits; busca también en RAM descomprimida.
3. Si esperas un alfabeto con índices consecutivos, usa búsqueda relativa:

```powershell
& $rtk proxy python tools/ps2tool.py relative work/original/OVL/KART.BIN 'START' reports/relative.json --width 1
```

4. La búsqueda compara diferencias de códigos módulo 256/65536. Solo funciona cuando existe esa relación aritmética; no descubre por magia el orden japonés de una tabla propietaria.
5. Confirma cada asignación en la rutina que selecciona el glifo. Crea una tabla explícita, por ejemplo `8140= `, con bytes tratados en el orden en que aparecen.
6. Registra terminador, salto de línea, color, retrato, espera, variables y elecciones. No traduzcas operandos ni IDs como si fueran texto.

### Reinserción MGC

Ya existe `reports/messages.json` con 197 registros. Edita solo `target`; `null` conserva texto original.

```powershell
& $rtk proxy python tools/mgc_text.py import work/original/MSG.MGC reports/messages.json --out work/mods/MSG.MGC
```

El script valida identidad SHA-256, claves, offsets, original, presupuesto de bytes y secuencias `\n`/printf reconocidas. Mantiene cada valor dentro de su longitud original y rellena con espacios. Esto conserva tamaño, pero los espacios finales pueden afectar alineación: hay que verificarlo en pantalla. No se implementó expansión de mensajes ni validación de códigos propietarios todavía desconocidos.

Para cadenas terminadas en NUL del ELF, selecciona filas del JSONL, colócalas en un **array JSON** y añade `target`. Usa solo candidatos confirmados del mismo archivo:

```powershell
& $rtk proxy python tools/text_patch.py work/original/SLPM_626.43 reports/reviewed_main.json work/mods/SLPM_626.43
```

Comprueba bytes originales, terminador, solapamientos, tamaño y controles conocidos. Rellena con NUL sin mover el terminador exterior ni los punteros. Si el consumidor usa longitudes explícitas o controles desconocidos, no uses este método sin adaptarlo.

Para ampliar cadenas, primero identifica el asignador y la rutina consumidora. Coloca el bloque nuevo en memoria realmente reservada; cambia punteros, tamaños y relocaciones necesarios. Un hueco de ceros o un BSS de overlay no es espacio libre demostrado.

## 5. Fuentes y gráficos

Los atlas `reports/font18_high.png` y `font24_high.png` se acompañan de JSON con índice, código candidato y offset de bitmap.

Estructura MFFN observada:

| Offset | Campo |
|---|---|
| 0x00 | `MFFN0100` |
| 0x08 | cantidad de glifos, u16 little-endian |
| 0x0A | profundidad observada: 4 |
| 0x0C | bytes por glifo, u16 little-endian |
| 0x0E/0x0F | anchura/altura |
| 0x20 | offset de tabla, u32 little-endian |
| 0x24 | offset de bitmap, u32 little-endian |
| Tabla | códigos de 16 bits big-endian, compatibles parcialmente con CP932 |
| Bitmap | glifos contiguos, 4 bpp, nibble alto primero |

La mezcla de endian es real en estos bytes. No se interpretaron todos los campos del encabezado ni su posible paleta. Los atlas muestran intensidad `índice × 17`, no una reproducción garantizada del color del juego.

```powershell
& $rtk proxy python tools/mffn_font.py atlas work/original/DFPOP1W9.18G reports/font18_nuevo.png
# Sustituye un glifo por 162 bytes ya empaquetados a 4 bpp:
& $rtk proxy python tools/mffn_font.py replace work/original/DFPOP1W9.18G 120 work/glyph18.raw work/mods/DFPOP1W9.18G
```

El índice 120 es ilustrativo, no un slot declarado libre. Para empacar píxeles de 0 a 15: `byte = (pixel_0 << 4) | pixel_1`. En 24×24 usa 288 bytes.

Ñ, ñ, á, é, í, ó, ú, ü, ¿ y ¡ requieren dos cambios coordinados:

1. Dibuja el glifo en el atlas o bitmap.
2. Haz que el código de texto lo seleccione: asigna un código existente que hayas demostrado libre o amplía decodificador/tabla.

CP932 no codifica de forma general el español acentuado. Los scripts fallan expresamente con esos caracteres en lugar de perderlos. Para una primera prueba usa ASCII; para traducción final crea un encoder que convierta Unicode español a slots verificados y conserva una tabla reversible. Cambia las dos fuentes y todos los renderers usados por las pantallas afectadas. Comprueba anchos, baseline, kerning, avance, saltos de línea y clips. Añadir píxeles no añade soporte Unicode.

Para TIM2, la [documentación de OpenKh](https://openkh.dev/common/tm2.html) describe cabecera, imágenes, CLUT y registros GS. Extrae primero el miembro MRG; `.t2c` puede tener una envoltura antes de `TIM2`. Respeta dimensiones, formato indexado, paleta, mipmaps, alfa y swizzle cuando realmente se use. El TEX0 y la ruta de subida determinan cómo interpreta GS los bytes; no apliques un algoritmo de swizzle universal.

Una textura de menú no contiene necesariamente todo el layout: `.map`/`.lbn` pueden definir UV y posiciones. Una traducción más ancha puede requerir cambiar ambos.

Para prototipos, PCSX2 permite volcado y sustitución de texturas, documentado por el [proyecto PCSX2](https://pcsx2.net/blog/2023/q1-2022-progress-report/). Captura la pantalla objetivo con dumping, edita el recurso identificado y prueba replacement. Mantén versión/configuración registradas. Un pack de replacement es específico del emulador: no reinserta cambios en la ISO ni garantiza funcionamiento en PS2 real.

## 6. Reconstrucción conservadora

Estructura de trabajo:

```text
BombermanLand3JPN.iso       original
work/original/             archivos extraídos
work/containers/           slots MRG extraídos
work/mods/                 SOLO archivos de disco modificados, mismas rutas
work/ghidra/               proyecto y análisis
reports/                   hashes, catálogos, candidatos, atlas
tools/                     scripts
```

Para modificar una textura dentro de un MRG, prepara una carpeta con los slots revisados, conservando nombres numerados y tamaños. Usa el mismo original como plantilla:

```powershell
& $rtk proxy python tools/mrgtool.py repack work/original/MENU/TITLE.MRG work/title_mods work/mods/MENU/TITLE.MRG
```

El repacker solo sustituye slots de longitud exacta. Conserva tabla y campos desconocidos. Si cambias tamaño útil dentro de un slot, su campo de longitud candidato también puede necesitar actualización: el script deliberadamente no lo adivina. Conserva el tamaño de miembro en esta fase.

Después crea una ISO nueva:

```powershell
& $rtk proxy python tools/ps2tool.py patch BombermanLand3JPN.iso reports/iso_manifest.json work/mods work/BombermanLand3_test.iso
```

`patch` verifica hash del disco y disposición del manifiesto contra el propio ISO. Rechaza archivos nuevos, tamaños distintos y extents solapados. Copia toda la ISO y sustituye bytes en el LBA original. Verifica hashes de las sustituciones y escribe un informe `.patch.json`. No elimina ni compacta DUMMYFILE.DAT, no altera directorios y no sobrescribe salidas existentes.

La igualdad de tamaño conserva el sistema de archivos; no demuestra validez de checksums, índices internos o semántica de los recursos. Esa validación corresponde al formato y al juego.

No reconstruyas inicialmente con un `mkisofs` genérico. Puede cambiar orden, alineación y LBA. Para admitir crecimiento futuro necesitarás mapear lectores por sectores, ampliar índices de contenedores, actualizar ISO9660 y cualquier estructura UDF aplicable, y corregir referencias del juego. Debe probarse con arranque completo.

Una carpeta extraída no funciona automáticamente como sustituto de `cdrom0:`. Para usar host filesystem necesitas soporte del loader o parchear la abstracción de archivos. Hasta demostrar esa ruta, usa la ISO conservadora; para gráficos, el replacement de PCSX2 permite iteraciones más rápidas.

## 7. Comprobaciones y orden recomendado

```powershell
& $rtk proxy python tools/test_tools.py
```

Tres pruebas agrupan validaciones de ISO sintético, copia/reinserción, conservación del original, límites, rutas, punteros, presupuestos, controles, texto NUL y recursos reales. Se validaron las 3,152 entradas MRG, las dos fuentes y roundtrip idéntico de MSG.MGC y FONT.MRG. No se ejecutó el script Ghidra dentro de Ghidra ni se arrancó el juego en PCSX2.

Orden de hitos:

1. **Completado:** extraer ISO, registrar hashes y LBA, reconocer contenedores, producir catálogos y atlas.
2. **Próximo:** confirmar un mensaje y una fuente en PCSX2; traducir una pantalla con ASCII, reconstruir y arrancar en frío.
3. Añadir caracteres españoles con mapeo confirmado; probar ambos tamaños y menús gráficos.
4. Seguir lector `.DIG` y cargador `MWo3`; documentar índices, compresión y relocaciones antes de escribir repackers específicos.
5. Construir catálogo completo por pantalla y minijuego: original, traducción ES/EN, contexto, controles, presupuesto, estado de prueba y captura.
6. Completar traducción, gráficos, guardado/carga, errores de memoria, selección de nombre y todas las ramas de diálogo.
7. Empezar prueba nativa con un recurso y función pura; después un minijuego. Evaluar GS/VU, overlays e IOP antes de prometer el puerto completo.

El objetivo inmediato verificable es una pantalla traducida que cargue desde una ISO modificada. La traducción completa y el puerto completo siguen siendo proyectos posteriores; los scripts no pretenden haberlos realizado.
