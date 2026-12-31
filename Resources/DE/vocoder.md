Eine Aufnahme - das Wort - formt den Klang des Layers: der Layer spricht es auf dem Ton, den du spielst. Das Mikrofon beim Spielen (LIVE) folgt.

- **SET** — das Wort: jedes Set der Bibliothek, deine Aufnahmen unter **Vocoder**. **(no set)** lässt den Klang, wie er ist.
- **BANDS** — 8, 16 oder 24 Bänder. Mehr Bänder: deutlichere Worte. Weniger: rauer, mehr Maschine.
- **SPEED** — das Tempo des Worts: 2 ist doppelt so schnell, 0.5 halb so schnell. Die Tonhöhe bleibt der gespielte Ton.
- **SMOOTH** — wie schnell ein Band abfällt, in ms. Kurz: jeder Laut des Worts steht für sich. Lang: sie laufen ineinander.
- **LOOP** — das Wort wiederholt sich, solange eine Taste gehalten wird. Aus: es wird einmal gesprochen, dann schweigt der Layer bis zur nächsten Taste.
- **MIX** — der Vocoder-Klang gegen den eigenen Klang des Layers.
- Das Wort beginnt mit einer Taste, die gespielt wird, während keine andere gehalten ist; Tasten auf eine gehaltene laufen im Wort weiter. Ist es zu Ende, startet jede Taste es neu. ARP und STEP SEQ starten es mit ihrer ersten Note.
- Das Wort läuft in seinem eigenen Tempo, egal welche Taste. Ein gehaltener Ton ist die Roboterstimme, ein Akkord ein Chor.
- Gib ihm einen hellen Klang: Sägezahn, FILTER offen. Was der Layer nicht enthält, kann das Wort nicht formen.
- **REC** (Titelzeile, nur in der JASS-App) — startet eine Aufnahme vom Mikrofon; noch einmal **REC** beendet sie, höchstens 60 s. Zeit und Pegel stehen im Modul.
- Die Aufnahme wird als `Take 001`, `Take 002`, ... in `%AppData%\JASS\Samples\Vocoder` gespeichert und ist sofort in der Bibliothek: in **SET** wählen, oder in **SAMPLER › SET** unter **Vocoder**, um sie auf den Tasten zu spielen.
- Stille vor dem ersten Laut wird abgeschnitten, die Aufnahme auf vollen Pegel gebracht. Den Rest kürzt du mit START / END des SAMPLER.
- Das Mikrofon ist das Gerät, das Windows als Standard-Aufnahmegerät führt. Es ist nur offen, solange REC leuchtet.
- **Kein Ton vom Mikrofon:** in Windows unter Einstellungen › System › Sound als Standardeingabe setzen und unter Einstellungen › Datenschutz und Sicherheit › Mikrofon Desktop-Apps zulassen.
- Aufnahmen im Samples-Ordner umbenennen oder löschen; JASS sieht es nach einem Neustart.
- In einer DAW hat das Modul kein REC: in der JASS-App aufnehmen, die Aufnahmen liegen in derselben Bibliothek.
