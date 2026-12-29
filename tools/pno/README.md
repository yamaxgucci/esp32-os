# Инструмент для PIANO

Делает `apps/piano/piano.pno` и `piano32.pno` из записей Salamander Grand Piano
V3 (Alexander Holm, CC BY 3.0). Нужен, только если меняют сам инструмент:
готовые файлы лежат в git. Записей в git нет.

Нужны Python с numpy и scipy, ffmpeg и gcc; 2 ГБ диска и около часа на 30 ядрах.

```
set PNO_DIR=F:\piano                                    где всё это лежит
gcc -O2 -shared -o %PNO_DIR%\enc.dll tools/pno/enc.c -static
python tools/pno/get.py                                 390 МБ записей, 1,2 ГБ распакованных
python tools/pno/fit.py                                 тоны 30 клавиш: m21.pkl ... m108.pkl
python tools/pno/pack.py                                piano.pno, piano32.pno
gcc -O2 -static -Iapps/common/pno -Iapps/common/wt -Iapps/piano tools/pno/play.c apps/common/pno/*.c apps/common/wt/wt_math.c -o %PNO_DIR%\play.exe
python tools/pno/compare.py [piano32.pno]               движок против записей
```

`PNO_JOBS` - сколько процессов (по умолчанию половина ядер), каждому нужно до
0,5 ГБ. Для `piano32.pno` сравнению нужна `play32.exe` - та же команда с `-DPNO_SMALL`.

| | |
|---|---|
| `lib.py` | чтение записей, полосы уха |
| `fit.py` | подбор тонов под запись (ESPRIT в подполосах, четыре слоя вместе) |
| `measure.py` | мера различия, отбор слышимых тонов |
| `codec.py`, `enc.c` | запись удара в 2-3 бита |
| `pack.py` | выравнивание клавиатуры и сборка файла; формат - `pno.h` |
| `play.c` | играет список нот в WAV; `PIECE=сек` - то же, что `piano OUT.WAV` |

Как это устроено и почему: [docs/plans/piano.md](../../docs/plans/piano.md).
