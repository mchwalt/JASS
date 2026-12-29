Nimmt deine Stimme als Sample auf. In dieser Version nimmt VOCODER nur auf: der Vocoder-Klang selbst - eine Aufnahme, die den Ton des Layers formt - und LIVE folgen.

- **REC** (Titelzeile, nur in der JASS-App) — startet eine Aufnahme vom Mikrofon; noch einmal **REC** beendet sie, höchstens 60 s. Zeit und Pegel stehen im Modul.
- Die Aufnahme wird als `Take 001`, `Take 002`, ... in `%AppData%\JASS\Samples\Vocoder` gespeichert und ist sofort in der Bibliothek: in **SAMPLER › SET** unter **Vocoder** wählen und auf den Tasten spielen.
- Stille vor dem ersten Laut wird abgeschnitten, die Aufnahme auf vollen Pegel gebracht. Den Rest kürzt du mit START / END des SAMPLER.
- Das Mikrofon ist das Gerät, das Windows als Standard-Aufnahmegerät führt. Es ist nur offen, solange REC leuchtet.
- **Kein Ton vom Mikrofon:** in Windows unter Einstellungen › System › Sound als Standardeingabe setzen und unter Einstellungen › Datenschutz und Sicherheit › Mikrofon Desktop-Apps zulassen.
- Aufnahmen im Samples-Ordner umbenennen oder löschen; JASS sieht es nach einem Neustart.
- In einer DAW hat das Modul kein REC: in der JASS-App aufnehmen, die Aufnahmen liegen in derselben Bibliothek.
