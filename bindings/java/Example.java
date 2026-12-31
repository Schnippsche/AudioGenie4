// SPDX-License-Identifier: LGPL-2.1-or-later
import audiogenie4.AudioGenie4;
import audiogenie4.AudioGenie4.Ag4;
import audiogenie4.AudioGenie4.AudioFile;
import java.io.PrintStream;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.Arrays;

/** The example of the Java binding: reads and changes the tags of a file.  Use a copy.     Usage: Example &lt;audio file&gt; &lt;image file&gt; */
public class Example {
    public static void main(String[] args) throws Exception {
        PrintStream out = new PrintStream(System.out, true, "UTF-8");
        String path = args[0];
        byte[] image = Files.readAllBytes(Paths.get(args[1]));
        String digest;

        out.println("version " + AudioGenie4.version());
        try (AudioFile song = new AudioFile(path)) {
            AudioGenie4.AudioProperties audio = song.audioProperties();
            out.println("mpeg audio: " + (song.identity().container == Ag4.CONTAINER_MPEG_AUDIO ? "yes" : "no"));
            out.println(audio.sampleRate + " Hz, " + audio.channels + " channel(s), " + audio.durationMs + " ms");
            digest = hex(song.audioDigest(Ag4.DIGEST_MD5));
            out.println("digest " + digest);

            // the general fields, and a field with a name of its own
            song.setField(Ag4.FIELD_TITLE, "Gr\u00fc\u00dfe aus \u6771\u4eac");
            song.setField(Ag4.FIELD_ARTIST, "An Artist");
            song.setField("MOOD", "Calm");
            out.println("edited title: " + song.getEditedField(Ag4.FIELD_TITLE));
            out.println("changes: " + (song.hasChanges() ? "yes" : "no"));
            song.save();

            // a picture goes into a tag
            AudioGenie4.Tag tag = song.tags().stream().filter(t -> t.info.type == Ag4.TAG_ID3V2_3 || t.info.type == Ag4.TAG_ID3V2_4).findFirst().get();
            song.addPicture(tag.id, Ag4.PICTURE_FRONT_COVER, image, "Front");
            song.setItemText(tag.id, "TXXX", "42", "Answer", null);
            song.save();
        }

        try (AudioFile song = new AudioFile(path)) {
            out.println("title: " + song.getField(Ag4.FIELD_TITLE));
            out.println("artists: " + String.join(", ", song.getFieldValues(Ag4.FIELD_ARTIST)));
            out.println("mood: " + song.getField("MOOD"));
            out.println("composer: " + orNone(song.getField(Ag4.FIELD_COMPOSER)));
            for (AudioGenie4.Tag tag : song.tags()) {
                out.println("tag of type " + tag.info.type);
                for (AudioGenie4.Item item : song.items(tag.id))
                    out.println("  " + item.key + " [" + (item.description == null ? "" : item.description) + "] = " + String.join(" / ", item.texts));
            }
            for (AudioGenie4.Picture p : song.pictures()) {
                boolean same = Arrays.equals(song.readPicture(p.id), image);
                out.println("picture: " + p.mimeType + ", " + p.info.width + " x " + p.info.height + ", " + p.info.size + " bytes, " + p.description + ", " + (same ? "same bytes" : "OTHER BYTES"));
            }
            out.println("audio unchanged: " + (hex(song.audioDigest(Ag4.DIGEST_MD5)).equals(digest) ? "yes" : "no"));
            for (AudioGenie4.Picture p : song.pictures()) song.removePicture(p.id);
            song.removeField(Ag4.FIELD_ARTIST);
            song.save();
            out.println("after the removal: " + song.pictures().size() + " picture(s), artist " + orNone(song.getField(Ag4.FIELD_ARTIST)));
        }

        try {
            new AudioFile(path + ".missing").close();
        } catch (AudioGenie4.AudioGenieException e) {
            out.println("missing file: " + AudioGenie4.statusName(e.status));
        }

        for (AudioGenie4.BatchResult r : AudioGenie4.openAll(Arrays.asList(path, path + ".missing"), null)) {
            out.println("batch: " + AudioGenie4.statusName(r.status) + ", " + (r.file == null ? "no file" : r.file.getField(Ag4.FIELD_TITLE)));
            if (r.file != null) r.file.close();
        }

        try (AudioGenie4.Config config = new AudioGenie4.Config()) {
            out.println("warnings of the configuration: " + config.load("BatchThreads = 2\nNoSuchKey = 1\n").size());
            out.println("batch threads: " + config.getInt(Ag4.OPT_BATCH_THREADS));
        }
    }

    private static String orNone(String text) { return text == null ? "(none)" : text; }

    private static String hex(byte[] bytes) {
        StringBuilder result = new StringBuilder();
        for (byte b : bytes) result.append(String.format("%02x", b));
        return result.toString();
    }
}
