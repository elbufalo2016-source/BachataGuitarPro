# BACHATA GUITAR PRO - by chogemanrd

## Obtener el VST3 sin instalar programas de desarrollo
1. Crea un repositorio en github.com y sube TODO el contenido de esta carpeta, incluida `.github`
   (es una carpeta oculta; GitHub Desktop la sube sin problema).
2. Abre la pestaña Actions y espera a que termine "Compilar VST3".
3. Descarga BachataGuitarPro-Windows (o -macOS).

## Instalar
- Windows: copia la carpeta `BACHATA GUITAR PRO.vst3` en `C:\Program Files\Common Files\VST3`
- Mac: cópiala en `/Library/Audio/Plug-Ins/VST3` (sin firma de Apple, macOS puede bloquearla)
- FL Studio: Options > Manage plugins > Find installed plugins

## Compilar en tu PC (Visual Studio 2022 o Xcode, CMake y Git)
    cmake -B build
    cmake --build build --config Release

## Sonidos reales
Pon archivos WAV en `Documentos/BachataGuitarPro/Samples`, con el número de nota MIDI como nombre:
`40.wav`, `45.wav`, `52.wav`, `60.wav`... y para mute `mute_60.wav`. Vuelve a cargar el plugin.
Sin muestras suena una cuerda modelada. Usa grabaciones propias o con licencia para venderlas.

## Keyswitches (notas MIDI 24-27)
24 Legato / hammer-on / pull-off, 25 Mute, 26 Slide, 27 Tremolo

## Licencia
JUCE tiene sus propias condiciones para productos comerciales: revísalas en juce.com antes de vender.
