' SPDX-License-Identifier: LGPL-2.1-or-later
' The example of the VB.NET binding: reads and changes the tags of a file.  Use a copy.     Usage: Example <audio file> <image file>
Option Strict On
Option Infer On

Imports System
Imports System.IO
Imports System.Linq
Imports System.Text
Imports AudioGenie4

Public Module Example
    Public Function Main(ByVal args As String()) As Integer
        Console.OutputEncoding = New UTF8Encoding(False)
        Dim path As String = args(0)
        Dim image As Byte() = File.ReadAllBytes(args(1))
        Dim digest As String

        Console.WriteLine("version " & AudioFile.LibraryVersion.ToString())
        Using song As New AudioFile(path)
            Dim audio As AudioProperties = song.AudioProperties
            Console.WriteLine("mpeg audio: " & If(song.Identity.Container = Ag4.CONTAINER_MPEG_AUDIO, "yes", "no"))
            Console.WriteLine("{0} Hz, {1} channel(s), {2} ms", audio.SampleRate, audio.Channels, audio.DurationMs)
            digest = Hex(song.AudioDigest(Ag4.DIGEST_MD5))
            Console.WriteLine("digest " & digest)

            ' the general fields, and a field with a name of its own
            song.SetField(Ag4.FIELD_TITLE, "Grüße aus 東京")
            song.SetField(Ag4.FIELD_ARTIST, "An Artist")
            song.SetField("MOOD", "Calm")
            Console.WriteLine("edited title: " & song.GetEditedField(Ag4.FIELD_TITLE))
            Console.WriteLine("changes: " & If(song.HasChanges, "yes", "no"))
            song.Save()

            ' a picture goes into a tag
            Dim tag As Tag = song.GetTags().First(Function(t) t.Info.Type = Ag4.TAG_ID3V2_3 OrElse t.Info.Type = Ag4.TAG_ID3V2_4)
            song.AddPicture(tag.Id, Ag4.PICTURE_FRONT_COVER, image, "Front")
            song.SetItemText(tag.Id, "TXXX", "42", "Answer")
            song.Save()
        End Using

        Using song As New AudioFile(path)
            Console.WriteLine("title: " & song.GetField(Ag4.FIELD_TITLE))
            Console.WriteLine("artists: " & String.Join(", ", song.GetFieldValues(Ag4.FIELD_ARTIST)))
            Console.WriteLine("mood: " & song.GetField("MOOD"))
            Console.WriteLine("composer: " & If(song.GetField(Ag4.FIELD_COMPOSER), "(none)"))
            For Each tag As Tag In song.GetTags()
                Console.WriteLine("tag of type " & tag.Info.Type.ToString())
                For Each item As Item In song.GetItems(tag.Id)
                    Console.WriteLine("  {0} [{1}] = {2}", item.Key, item.Description, String.Join(" / ", item.Texts))
                Next
            Next
            For Each p As Picture In song.GetPictures()
                Dim same As Boolean = song.ReadPicture(p.Id).SequenceEqual(image)
                Console.WriteLine("picture: {0}, {1} x {2}, {3} bytes, {4}, {5}", p.MimeType, p.Info.Width, p.Info.Height, p.Info.Size, p.Description, If(same, "same bytes", "OTHER BYTES"))
            Next
            Console.WriteLine("audio unchanged: " & If(Hex(song.AudioDigest(Ag4.DIGEST_MD5)) = digest, "yes", "no"))
            For Each p As Picture In song.GetPictures()
                song.RemovePicture(p.Id)
            Next
            song.RemoveField(Ag4.FIELD_ARTIST)
            song.Save()
            Console.WriteLine("after the removal: {0} picture(s), artist {1}", song.GetPictures().Length, If(song.GetField(Ag4.FIELD_ARTIST), "(none)"))
        End Using

        Try
            Dim missing As New AudioFile(path & ".missing")
            missing.Dispose()
        Catch e As AudioGenieException
            Console.WriteLine("missing file: " & AudioFile.StatusName(e.Status))
        End Try

        For Each r As BatchResult In AudioFile.OpenAll(New String() {path, path & ".missing"})
            Console.WriteLine("batch: {0}, {1}", AudioFile.StatusName(r.Status), If(r.File Is Nothing, "no file", r.File.GetField(Ag4.FIELD_TITLE)))
            If r.File IsNot Nothing Then r.File.Dispose()
        Next

        Using config As New AudioConfig()
            Console.WriteLine("warnings of the configuration: " & config.Load("BatchThreads = 2" & vbLf & "NoSuchKey = 1" & vbLf).Length.ToString())
            Console.WriteLine("batch threads: " & config.GetInt(Ag4.OPT_BATCH_THREADS).ToString())
        End Using
        Return 0
    End Function

    Private Function Hex(ByVal bytes As Byte()) As String
        Return BitConverter.ToString(bytes).Replace("-", "").ToLowerInvariant()
    End Function
End Module
