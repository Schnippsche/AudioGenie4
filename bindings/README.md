# Bindings

AudioGenie4 has a plain C interface. These bindings make it comfortable in seven languages. Each is one or two source files that you add to your project; there are no packages yet.

| Language | Files | Needs | Tested |
|---|---|---|---|
| C# | [csharp/AudioGenie4.cs](csharp/AudioGenie4.cs) | .NET Framework 4.5 or .NET | x64 and x86, .NET Framework |
| VB.NET | [vbnet/AudioGenie4.vb](vbnet/AudioGenie4.vb) | .NET Framework 4.5 or .NET | x64 and x86, .NET Framework |
| Python | [python/audiogenie4.py](python/audiogenie4.py) | Python 3.8 | Windows x64 and x86, Linux |
| Java | [java/audiogenie4/AudioGenie4.java](java/audiogenie4/AudioGenie4.java) | Java 8 and [JNA](https://github.com/java-native-access/jna) 5 | Windows x64 |
| Delphi | [delphi/AudioGenie4.pas](delphi/AudioGenie4.pas) | Delphi 2009 or Free Pascal 3.2 | Free Pascal on Linux; **not with Delphi itself** |
| VB6 | [vb6/modAudioGenie4.bas](vb6/modAudioGenie4.bas), [vb6/clsAudioFile.cls](vb6/clsAudioFile.cls) | the 32-bit library | **not tested** |
| XProfan | [xprofan/AudioGenie4.inc](xprofan/AudioGenie4.inc) | XProfan 11, the 32-bit library | **not tested** |

VB6 and XProfan have no compiler that could run in the checks. Reports, good or bad, are welcome.

## What they have in common

- **Two layers.** Every binding declares all functions, constants and structures of [ag4.h](../include/ag4/ag4.h), which describes them. (XProfan imports the functions from the DLL; its file lists their parameters and the layout of the structures as comments.) On top of that is a small class for daily work: open, fields, tags, entries, pictures, save. In VB6 it covers
  most of this, in XProfan the general fields and saving.
- **The library** (`ag4.dll`, `libag4.so`, `libag4.dylib`) must have the architecture of the program and be found by the system: next to the program or in its search path. On Linux keep both files of the package, `libag4.so.1` and the link `libag4.so`.
- **Text** is an ordinary string of the language. AG4 itself uses UTF-8.
- **A value that is not there** is `null`, `Nothing` or `None`; in Delphi, VB6 and XProfan an empty string.
- **Errors** are exceptions with the status and the message; in XProfan the status is returned.
- **IDs** of tags, entries and pictures are valid until the next save.
- **Close what you open**: `using`, `with`, `try`-with-resources, `Free` or `CloseFile`.

## In short

C#:

```csharp
using (var song = new AudioFile("song.mp3"))
{
    Console.WriteLine(song.GetField(Ag4.FIELD_TITLE));
    song.SetField(Ag4.FIELD_TITLE, "New title");
    song.Save();
}
```

VB.NET:

```vb
Using song As New AudioFile("song.mp3")
    Console.WriteLine(song.GetField(Ag4.FIELD_TITLE))
    song.SetField(Ag4.FIELD_TITLE, "New title")
    song.Save()
End Using
```

Python:

```python
import audiogenie4 as ag4

with ag4.AudioFile("song.mp3") as song:
    print(song.get_field(ag4.FIELD_TITLE))
    song.set_field(ag4.FIELD_TITLE, "New title")
    song.save()
```

Java:

```java
try (AudioFile song = new AudioFile("song.mp3")) {
    System.out.println(song.getField(Ag4.FIELD_TITLE));
    song.setField(Ag4.FIELD_TITLE, "New title");
    song.save();
}
```

Delphi:

```pascal
Song := TAudioFile.Create('song.mp3');
try
  WriteLn(Song.GetField(AG4_FIELD_TITLE));
  Song.SetField(AG4_FIELD_TITLE, 'New title');
  Song.Save;
finally
  Song.Free;
end;
```

VB6:

```vb
Dim song As New clsAudioFile
song.OpenFile "song.mp3"
Debug.Print song.GetField(AG4_FIELD_TITLE)
song.SetField AG4_FIELD_TITLE, "New title"
song.Save
song.CloseFile
```

XProfan:

```
$I AudioGenie4.inc
Var dll& = Ag4Load("ag4.dll")
Var song& = Ag4Open("song.mp3")
Print Ag4GetField(song&, &AG4_FIELD_TITLE)
Ag4SetField song&, &AG4_FIELD_TITLE, "New title"
Print Ag4Save(song&)
Ag4Close song&
FreeDLL dll&
```

C#, VB.NET, Python, Java and Delphi have a longer example next to the binding (`Example.*`, `example.py`); all of them do the same and print [the same lines](example-output.txt).

## After a change of ag4.h

The part between `AG4-GENERATED-BEGIN` and `AG4-GENERATED-END` is written by a script:

```
py bindings/generate.py            writes the generated parts again
py bindings/generate.py --check    only checks them
py bindings/test.py <library>      checks them and runs the examples
```

`test.py` takes what the machine has: Windows PowerShell for .NET, a JDK and the path of the JNA jar in `JNA_JAR` for Java, Free Pascal on Linux for Delphi.
