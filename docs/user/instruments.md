# Built-in instruments

Since v0.14 MiniDAW has twenty built-in software instruments besides the **Synth** and the **Drum Kit**. They are **calculated, not sampled**: there are no sample files to download or to keep on the disk, a project that uses them is as small as before, and they sound the same on every computer.

**How to use one.** Select a Software Instrument track, then double-click an instrument in the Browser (the *Inst* tab), drag it onto the track, or open the instrument menu of the track in the Inspector. A drag onto empty space makes a new track.

Every instrument has the same three controls:

| Control | What it does |
| --- | --- |
| **Volume** | Level of the instrument (a squared curve, so the lower half is fine adjustment). |
| **Tone** | Brightness: more harmonics at the top (or a more open filter), fewer at the bottom. 0.5 is the normal setting. |
| **Release** | A factor for how long the sound lasts after you let go of the key (0.25 to 4 times). |

All of them are **velocity sensitive** (a hard key is louder and brighter) and have **16 voices**; the 17th note takes the voice that has been released the longest.

| Instrument | Group | How it is made |
| --- | --- | --- |
| **Grand Piano** | Keys | 14 decaying partials with a little string stiffness (inharmonicity), a hammer noise, longer notes at the bottom |
| **Rhodes Piano** | Keys | Frequency modulation with a bright "bark" at the start of the note |
| **Harpsichord** | Keys | Plucked string model (bright, short) |
| **Hammond Organ** | Organ | Nine drawbars, key click and percussion, a gentle Leslie-like movement |
| **Pipe Organ** | Organ | Stops 16', 8', 4' and a mixture, a slow attack and a long release |
| **FM Synthesizer** | Synth | Two frequency-modulation pairs, metallic and bell-like |
| **Synth Pad** | Synth | Six detuned sawtooth waves, filter, slow attack |
| **Supersaw Lead** | Synth | Seven detuned sawtooth waves, vibrato after a short delay |
| **808 Bass** | Bass | A sine wave that falls in pitch at the start, soft saturation, a long decay |
| **Electric Bass** | Bass | Plucked string model, dark |
| **Acoustic Steel Guitar** | Guitar | Plucked string model, bright, long |
| **Acoustic Nylon Guitar** | Guitar | Plucked string model, soft |
| **Electric Guitar** | Guitar | Plucked string model through an amplifier model (overdrive and speaker filter) |
| **String Ensemble** | Strings | Six detuned sawtooth waves, slow attack, vibrato |
| **Harp** | Strings | Plucked string model, rings for a long time |
| **Flute** | Winds | Sine wave with a little breath noise and vibrato |
| **Alto Saxophone** | Winds | Sawtooth and pulse wave through formant filters, breath noise |
| **Trumpet** | Brass | Sawtooth and pulse wave, the filter opens during the attack |
| **Vibraphone** | Mallets | Three bar partials (1 : 4 : 10) and the slow tremolo of the motor |
| **Choir** | Voice | Three detuned waves through the formants of an "ah" |

**What they are not.** They are models, not recordings: a Grand Piano that is calculated sounds like a good electronic piano, not like a concert hall. For the real thing use a VST3 instrument (see *plugins.md*). The Qt version of MiniDAW plays projects that use these instruments but has no menu entry for them; use the Native or the Vulkan version to choose them.

The instruments are processed with the project's sample rate and use no memory that grows while you play.
