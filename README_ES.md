<h1 align="center">CraftedWorldRecomp</h1>

<p align="center"><img src="docs/icon/icon_512.png" width="180" alt="CraftedWorldRecomp"></p>

<p align="center">
  <a href="README.md">English</a> · <b>Español</b>
</p>

<p align="center">
  <img alt="Version" src="https://img.shields.io/badge/Version-0.2.0-F5B81C?style=flat-square">
  <img alt="Juego" src="https://img.shields.io/badge/Juego-1.0.0-6CA82B?style=flat-square">
  <img alt="Linux" src="https://img.shields.io/badge/Linux-x86--64-1F6FEB?style=flat-square&logo=linux&logoColor=white">
  <img alt="Windows" src="https://img.shields.io/badge/Windows-x86--64-1F6FEB?style=flat-square">
  <img alt="Vulkan" src="https://img.shields.io/badge/Vulkan-1.3-AC162C?style=flat-square&logo=vulkan&logoColor=white">
  <a href="LICENSE"><img alt="License" src="https://img.shields.io/badge/License-MIT-3DA639?style=flat-square"></a>
</p>

<p align="center">
  <a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>
</p>

> **Trae tu propio juego.** Necesitas tu propia copia de *Yoshi's Crafted World* para Nintendo Switch, **versión 1.0.0**, en un
> archivo `.nup` o en una carpeta que tenga dentro `exefs` y `romfs` (no sirven los archivos NSP ni XCI). La versión 1.0.1 no funciona.
> Este repositorio **no incluye archivos, código ni recursos del juego**, y no ayuda a conseguirlos. Todo lo que sale del juego se
> crea en tu PC, a partir de tu copia.

> [!IMPORTANT]
> **¿Usas este proyecto como referencia?** ¡Me alegra si te sirve de ayuda! Si usas este repositorio como referencia o te
> inspiras en cómo implementé alguna función para el tuyo (aunque reescribas el código desde cero o con IA), se agradecería un
> montón una mención o un enlace en tus créditos. Ayuda mucho a visibilizar el tiempo y las pruebas que hay detrás.

## ¿Qué es esto?

El juego de Nintendo Switch *Yoshi's Crafted World*, recompilado estáticamente como un programa nativo de PC. **No** es un
emulador: el código ARM64 del juego se traduce antes a C, se compila para tu PC y se une a un programa con gráficos en Vulkan,
controles de PC, un instalador y un menú de ajustes.

La 0.2.0 es una versión temprana, para probar. El juego es jugable, pero aún no se ha completado de principio a fin, así que puede
haber fallos: guarda una copia de tu carpeta `save/`.

## Qué añade

- **Fotogramas por segundo:** 60, 120, 144 o 240, siempre con el juego a su velocidad.
- **Formas de pantalla:** 16:9, 16:10, 21:9 y 32:9, con una cámara más amplia si quieres y los contadores en los bordes o
  centrados.
- **Imagen:** resolución interna y dinámica, SMAA, escalado AMD FSR 1, nitidez, texturas más definidas, filtrado anisotrópico hasta
  16x, y las sombras, el desenfoque de fondo, el de movimiento, el resplandor y la viñeta del juego, que puedes cambiar o quitar.
- **Accesibilidad:** se pueden quitar las barras de las cinemáticas, ver rojas desde el principio las monedas rojas disfrazadas y ver también las nubes aladas ocultas.
- **Mods y traducciones:** pon cada uno en su propia carpeta dentro de `mods/`, tal como se hacen para la consola (con su `romfs`), o
  un archivo `.pak` suelto. En **Esc** > **Juego** > **Mods** se activan y desactivan; los archivos de tu juego no se tocan.
- **De uno a cuatro jugadores:** el juego tiene dos; el tercero y el cuarto los añade esta versión.
- **Teclado y ratón, o mandos:** se puede cambiar cada botón, y el juego muestra los botones de lo que estés usando.
- **Vibración para cada jugador,** con vibración HD en un DualSense por cable o Bluetooth.
- **Shaders preparados antes de jugar,** para que el juego no vaya a tirones mientras los crea.
- **Instalador, menú de ajustes y actualizaciones** dentro del programa, en diez idiomas además del inglés.

| ![El instalador](docs/images/installer.png) | ![Instalando](docs/images/installing.png) |
| :---: | :---: |
| Elige la carpeta de tu juego | El juego se crea en tu PC, una sola vez |
| ![La página de gráficos](docs/images/graphics.png) | ![La página de controles](docs/images/controls.png) |
| Ajustes gráficos | Se puede cambiar cada botón |

## Empezar a jugar

### Qué necesitas

- Linux (x86-64) con glibc 2.35 o más nueva: Ubuntu 22.04, Debian 12, Fedora 36, Arch...
- O Windows 11 (x86-64); con tarjetas AMD es experimental
- Una tarjeta gráfica con Vulkan 1.3 y el controlador al día
- Un procesador de 64 bits (mejor con AVX2), mejor si tiene 4 núcleos o más
- 8 GB de RAM con una tarjeta gráfica dedicada (mejor 16 GB). **Con gráfica integrada, 16 GB:** en Windows con 8 GB, la gráfica
  no puede usar suficiente memoria y el juego se cierra al empezar (el instalador te avisa y te deja continuar)
- Unos 12 GB libres
- Tu propia copia del juego, versión 1.0.0, en un archivo `.nup` o en una carpeta con `exefs` y `romfs`

### Versión del juego compatible

| Versión del juego | Identificador (build ID) de `exefs/main` | Funciona |
| --- | --- | --- |
| 1.0.0 | `7253A3BBE715D092` | Sí |
| 1.0.1 (actualización de abril de 2019) | `44AE9FD12897C702` | No |

**El instalador lo comprueba** en cuanto la eliges, antes de copiar nada: busca `exefs` y `romfs`, lee el identificador de
`exefs/main` y mira que esté `sdk`. Si es la versión 1.0.1, te lo dice y no sigue; si es otro juego, tampoco. No compara todos los
archivos, así que en ese momento no detecta un `romfs` dañado.

### Inicio rápido (Linux)

1. Descarga el AppImage de [Releases](https://github.com/CitrineEchoes/CraftedWorldRecomp/releases) y ponlo en una carpeta propia.
2. Dale permiso de ejecución y ábrelo:
   ```sh
   chmod +x CraftedWorldRecomp-*-linux-x86_64.AppImage
   ./CraftedWorldRecomp-*-linux-x86_64.AppImage
   ```
3. Elige la carpeta de tu juego o suéltala en la ventana.
4. Pulsa **Instalar**. Copia los datos del juego, crea su código y prepara los shaders. Tarda varios minutos, una sola vez;
   en un procesador antiguo de 2 núcleos puede tardar horas.
5. Pulsa **Jugar**. Desde entonces, abrir el AppImage inicia el juego.

Más sobre Steam, actualizaciones y problemas al abrirlo (en inglés): [docs/linux.md](docs/linux.md).

### Controles

| En el juego | Teclado | Botones de Switch |
| --- | --- | --- |
| Moverse | W A S D | Stick izquierdo |
| Saltar; mantener para revolotear | K | A |
| Tragar | J | B |
| Lanzar un huevo | L, E o 3 | X, R o ZR |
| Agacharse | Q o 1 | L o ZL |
| Salto bomba | S + K en el aire | Stick izquierdo abajo + A en el aire |
| Pausa | Enter | + |

Es el Estilo A del juego. En otros mandos los botones van por posición. **Esc** o **F1** abre el menú de ajustes; con un mando, pulsa a
la vez sus dos botones centrales. **F11** cambia entre ventana y pantalla completa.

## Dónde se ha probado

| Sistema | Tarjeta gráfica | Estado |
| --- | --- | --- |
| Linux | NVIDIA GeForce RTX 5060 Laptop | Aquí se desarrolla y se juega |
| Linux | Intel, integrada | Solo pruebas cortas |
| Linux (Bazzite) | AMD Radeon, Lenovo Legion Go 2 | Instalado y jugado un rato, a 60 FPS |
| Windows 11 | NVIDIA GeForce RTX 5060 Laptop | Jugado a 60 FPS |
| Windows 11 | Intel, integrada | Funciona; solo pruebas cortas, por debajo de 60 FPS a una resolución alta |
| Windows | AMD | **Experimental:** desde la 0.1.2 hay un arreglo para los polígonos enormes y los pocos FPS, aún sin probar en una tarjeta real |

## Qué esperar

- Solo funciona la [versión 1.0.0 del juego](#versión-del-juego-compatible).
- El modo de tres y cuatro jugadores se ha probado sobre todo con mandos simulados, y pocos niveles hasta el final.
- La vibración HD solo se ha probado con mandos simulados. Con varios DualSense por cable, solo la tiene el primero.
- No hay eShop, amiibo ni HDR.
- Los mods que cambian el código del juego (`exefs`) no pueden funcionar, porque el código está recompilado. Los hechos para la
  versión 1.0.1 puede que tampoco.
- Si el juego se cierra solo, muestra qué pasó y dónde está el informe. Para crear uno: **Esc** > **Juego** > **Informar de un
  problema**. Adjúntalo en tu [issue](https://github.com/CitrineEchoes/CraftedWorldRecomp/issues); nada se envía solo.
- **Nunca** compartas la carpeta de instalación ni adjuntes archivos del juego: son de Nintendo.

## Por dentro

```text
Tu propia copia (exefs + romfs)
        │
        ▼
  Instalador: comprueba la versión del juego y copia sus datos
        │
        ▼
  tools/gen.py: de código ARM64 a C (solo en tu PC, nunca en este repositorio)
        │
        ▼
  Compilado para tu PC
        + runtime/ (servicios de la Switch, gráficos en Vulkan, sonido, controles, menú)
        │
        ▼
  El juego, funcionando de forma nativa
```

Documentación (en inglés):

- [Linux](docs/linux.md): instalar, actualizar, Steam y compilar el código
- [Windows](docs/BUILD-windows.md): compilar
- [Informes de errores](docs/CRASH-REPORTS.md): qué contienen y cómo se crean
- [Notas de la versión](docs/release-notes/0.2.0.md)

## Créditos y licencia

Está basado en **[CaptainRecomp](https://github.com/CitrineEchoes/CaptainRecomp)**, de CitrineEchoes y sus colaboradores, la versión de
PC de *Captain Toad: Treasure Tracker*. La lista completa de proyectos, autores y licencias está en el
[README en inglés](README.md#credits-and-licence).

El código de este repositorio usa la [licencia MIT](LICENSE). La parte que viene de CaptainRecomp tiene además una **condición de
atribución**: quien la use, adapte o porte, a mano o con una herramienta de IA, debe dar crédito a CaptainRecomp con un enlace a su
repositorio en su README y en sus créditos o notas de versión (detalles en [LICENSE](LICENSE)).

*Yoshi's Crafted World* y *Nintendo Switch* son marcas de Nintendo. Este es un proyecto de fans, no oficial y sin ánimo de lucro, sin
relación con Nintendo ni respaldo suyo. La licencia cubre solo el código de este proyecto. El icono es un dibujo propio.

## Donaciones

¡Gracias por las ganas de apoyar! Este proyecto se hace por puro gusto y no acepto donaciones. Si quieres devolver algo, lo mejor que
puedes hacer es dar una estrella al repositorio, reportar errores, compartirlo o dar crédito si te sirvió de referencia.

## Contribuir

Se agradecen los informes de fallos, los arreglos y las notas sobre cómo funciona en tu PC: empieza por
[CONTRIBUTING](CONTRIBUTING.md) (en inglés).

## Uso de IA

El código de esta versión y esta documentación se escribieron con IA (Claude, con Claude Code). El responsable dirige el proyecto, decide
qué tiene y cómo se ve, y lo prueba jugando. Los proyectos en los que se basa son obra de sus autores: mira
[Créditos y licencia](#créditos-y-licencia).
