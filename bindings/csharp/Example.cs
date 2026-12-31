// SPDX-License-Identifier: LGPL-2.1-or-later
// The example of the C# binding: reads and changes the tags of a file.  Use a copy.     Usage: Example <audio file> <image file>
using System;
using System.IO;
using System.Linq;
using System.Text;
using AudioGenie4;

public static class Example
{
    public static int Main(string[] args)
    {
        Console.OutputEncoding = new UTF8Encoding(false);
        string path = args[0];
        byte[] image = File.ReadAllBytes(args[1]);
        string digest;

        Console.WriteLine("version " + AudioFile.LibraryVersion);
        using (AudioFile song = new AudioFile(path))
        {
            AudioProperties audio = song.AudioProperties;
            Console.WriteLine("mpeg audio: " + (song.Identity.Container == Ag4.CONTAINER_MPEG_AUDIO ? "yes" : "no"));
            Console.WriteLine("{0} Hz, {1} channel(s), {2} ms", audio.SampleRate, audio.Channels, audio.DurationMs);
            digest = Hex(song.AudioDigest(Ag4.DIGEST_MD5));
            Console.WriteLine("digest " + digest);

            // the general fields, and a field with a name of its own
            song.SetField(Ag4.FIELD_TITLE, "Grüße aus 東京");
            song.SetField(Ag4.FIELD_ARTIST, "An Artist");
            song.SetField("MOOD", "Calm");
            Console.WriteLine("edited title: " + song.GetEditedField(Ag4.FIELD_TITLE));
            Console.WriteLine("changes: " + (song.HasChanges ? "yes" : "no"));
            song.Save();

            // a picture goes into a tag
            Tag tag = song.GetTags().First(t => t.Info.Type == Ag4.TAG_ID3V2_3 || t.Info.Type == Ag4.TAG_ID3V2_4);
            song.AddPicture(tag.Id, Ag4.PICTURE_FRONT_COVER, image, "Front");
            song.SetItemText(tag.Id, "TXXX", "42", "Answer");
            song.Save();
        }

        using (AudioFile song = new AudioFile(path))
        {
            Console.WriteLine("title: " + song.GetField(Ag4.FIELD_TITLE));
            Console.WriteLine("artists: " + string.Join(", ", song.GetFieldValues(Ag4.FIELD_ARTIST)));
            Console.WriteLine("mood: " + song.GetField("MOOD"));
            Console.WriteLine("composer: " + (song.GetField(Ag4.FIELD_COMPOSER) ?? "(none)"));
            foreach (Tag tag in song.GetTags())
            {
                Console.WriteLine("tag of type " + tag.Info.Type);
                foreach (Item item in song.GetItems(tag.Id))
                    Console.WriteLine("  {0} [{1}] = {2}", item.Key, item.Description, string.Join(" / ", item.Texts));
            }
            foreach (Picture p in song.GetPictures())
            {
                bool same = song.ReadPicture(p.Id).SequenceEqual(image);
                Console.WriteLine("picture: {0}, {1} x {2}, {3} bytes, {4}, {5}", p.MimeType, p.Info.Width, p.Info.Height, p.Info.Size, p.Description, same ? "same bytes" : "OTHER BYTES");
            }
            Console.WriteLine("audio unchanged: " + (Hex(song.AudioDigest(Ag4.DIGEST_MD5)) == digest ? "yes" : "no"));
            foreach (Picture p in song.GetPictures()) song.RemovePicture(p.Id);
            song.RemoveField(Ag4.FIELD_ARTIST);
            song.Save();
            Console.WriteLine("after the removal: {0} picture(s), artist {1}", song.GetPictures().Length, song.GetField(Ag4.FIELD_ARTIST) ?? "(none)");
        }

        try { new AudioFile(path + ".missing").Dispose(); }
        catch (AudioGenieException e) { Console.WriteLine("missing file: " + AudioFile.StatusName(e.Status)); }

        foreach (BatchResult r in AudioFile.OpenAll(new[] { path, path + ".missing" }))
        {
            Console.WriteLine("batch: {0}, {1}", AudioFile.StatusName(r.Status), r.File == null ? "no file" : r.File.GetField(Ag4.FIELD_TITLE));
            if (r.File != null) r.File.Dispose();
        }

        using (AudioConfig config = new AudioConfig())
        {
            Console.WriteLine("warnings of the configuration: " + config.Load("BatchThreads = 2\nNoSuchKey = 1\n").Length);
            Console.WriteLine("batch threads: " + config.GetInt(Ag4.OPT_BATCH_THREADS));
        }
        return 0;
    }

    private static string Hex(byte[] bytes) { return BitConverter.ToString(bytes).Replace("-", "").ToLowerInvariant(); }
}
