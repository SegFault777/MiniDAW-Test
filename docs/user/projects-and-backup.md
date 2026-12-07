# Projects that carry their files

A MiniDAW project (`.mdaw`) is a small text file. The audio is not inside it: it lies in files next to it or somewhere else on the disk. These commands (File menu, Vulkan and native versions) make sure that the audio goes where the project goes.

## Save Project as Package...
Choose a folder and a name. MiniDAW makes the folder `<name>` there with

| Inside | What goes there |
| --- | --- |
| `<name>.mdaw` | The project. All paths are relative to this folder, so the folder can be moved, copied to another computer, or synchronised. |
| `Audio/` | Recordings and imported audio. |
| `Samples/` | Loops that came from the loop library. |
| `Bounces/` | Tracks that were bounced in place. |

Every audio file that the project uses is copied. A file that several regions use is copied once; a recording that was never saved is written as a WAV file; a file that is missing on the disk but still in memory is rescued the same way. After the command the open project belongs to the package.

## Collect Files into Project
The same for a project that is already saved: audio that lies elsewhere is copied into the project's own `Audio`, `Samples` and `Bounces` folders and the project file now points there. Files that are in those folders already are not copied again, so you can run it as often as you like.

## Back Up Project (.zip)... and Open Backup...
Makes one ZIP archive of the project with its audio (`<name>/<name>.mdaw`, `<name>/Audio/...`). The open project is not changed. *Open Backup...* unpacks such an archive into a folder you choose and opens the project. WAV audio is stored as it is (it does not get smaller); the project file is compressed. Archives are limited to 4 GiB.

## Find Missing Files...
When a project is opened and an audio file is gone, the regions stay empty and the status bar says so. The command asks for a folder and looks in it and below for files with the same names; if a name exists several times, the one whose folders look most like the old path is taken. The found files are read in at once.

## Clean Up Unused Files...
Lists what is in `Audio`, `Samples` and `Bounces` (and the old `<name>_audio` folder) but not used by the project and deletes it after you confirm. **What the undo history still needs counts as used**: a file of a deleted track stays until the history is gone (after closing and opening the project again). The deletion is for good, it does not use the recycle bin.
