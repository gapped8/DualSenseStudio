# DualSense Studio

App nativa per Windows che gestisce DualSense e DualSense Edge. È scritta in C++ con Win32, in un solo eseguibile.

![Controller disegnati dall'app](docs/anteprima.png)

## Funzioni

- Elenco dei controller collegati via USB o Bluetooth, con stato della batteria.
- LED RGB: fino a quattro colori, luminosità e durata.
- Test di pulsanti, stick, grilletti e vibrazione.
- Calibrazione del centro e della corsa degli stick, con regolazione fine e backup.
- Pausa dei comandi mentre il controller è collegato via USB.
- Riconoscimento del colore del controller, modificabile a mano.

## Compilazione

Serve [llvm-mingw](https://github.com/mstorsjo/llvm-mingw), con la cartella `bin` nel `PATH`:

```powershell
.\Build.ps1
```

In alternativa, indica la cartella con `.\Build.ps1 -ToolchainBin <percorso>`. Il risultato è `DualSenseStudio.exe`.

I test non richiedono un controller:

```powershell
.\tests\Run.ps1
```

## Calibrazione

La calibrazione modifica i parametri del controller. Crea un backup prima di salvarli in modo permanente. Usi il programma a tuo rischio.

## File locali facoltativi

- `cpp-preview/art/`: foto dei controller, con i nomi elencati in `PadImages.rc`. Non sono incluse perché appartengono ai rispettivi titolari. Senza foto l'app usa un disegno vettoriale.
- `cpp-preview/Personale.h`: associa i propri controller a un colore.
- `toolchain.local`: percorso della cartella `bin` di llvm-mingw, se non è nel `PATH`.

Git li ignora.

## Licenza e crediti

Il codice è distribuito con [licenza MIT](LICENSE). La calibrazione è adattata da [dualshock-tools](https://github.com/dualshock-tools/dualshock-tools.github.io), anch'esso [MIT](third_party/dualshock-tools/LICENSE.txt).

Progetto non ufficiale, non affiliato a Sony Interactive Entertainment. DualSense e PlayStation sono marchi dei rispettivi titolari.
