// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "model/model.hpp"
#include "model/tags.hpp"

#include <ag4/ag4.h>

using namespace ag4;

TEST_CASE("tags model: the tag type numbers are the order of concept 5.1") {
    CHECK(AG4_TAG_NONE == 0);
    CHECK(AG4_TAG_ID3V1 == 1);
    CHECK(AG4_TAG_ID3V2_2 == 2);
    CHECK(AG4_TAG_ID3V2_3 == 3);
    CHECK(AG4_TAG_ID3V2_4 == 4);
    CHECK(AG4_TAG_APE1 == 5);
    CHECK(AG4_TAG_APE2 == 6);
    CHECK(AG4_TAG_LYRICS3V1 == 7);
    CHECK(AG4_TAG_LYRICS3V2 == 8);
    CHECK(AG4_TAG_VORBIS_COMMENT == 9);
    CHECK(AG4_TAG_MP4_ILST == 10);
    CHECK(AG4_TAG_ASF_CONTENT == 11);
    CHECK(AG4_TAG_ASF_EXTENDED == 12);
    CHECK(AG4_TAG_ASF_METADATA_LIBRARY == 13);
    CHECK(AG4_TAG_RIFF_INFO == 14);
    CHECK(AG4_TAG_RIFF_BEXT == 15);
    CHECK(AG4_TAG_RIFF_CART == 16);
    CHECK(AG4_TAG_RIFF_DISP == 17);
    CHECK(AG4_TAG_ID3V2_IN_CONTAINER == 18);
    CHECK(AG4_TAG_POSITION_UNKNOWN == 0);
    CHECK(AG4_TAG_POSITION_START == 1);
    CHECK(AG4_TAG_POSITION_END == 2);
    CHECK(AG4_TAG_POSITION_INSIDE == 3);
}

TEST_CASE("tags model: the field numbers are the order of concept 5.1") {
    CHECK(AG4_FIELD_NONE == 0);
    CHECK(AG4_FIELD_TITLE == 1);
    CHECK(AG4_FIELD_ARTIST == 2);
    CHECK(AG4_FIELD_ALBUM == 3);
    CHECK(AG4_FIELD_ALBUM_ARTIST == 4);
    CHECK(AG4_FIELD_COMPOSER == 5);
    CHECK(AG4_FIELD_GENRE == 6);
    CHECK(AG4_FIELD_YEAR == 7);
    CHECK(AG4_FIELD_DATE == 8);
    CHECK(AG4_FIELD_TRACK == 9);
    CHECK(AG4_FIELD_TRACK_TOTAL == 10);
    CHECK(AG4_FIELD_DISC == 11);
    CHECK(AG4_FIELD_DISC_TOTAL == 12);
    CHECK(AG4_FIELD_COMMENT == 13);
    CHECK(AG4_FIELD_LYRICS == 14);
    CHECK(AG4_FIELD_COPYRIGHT == 15);
    CHECK(AG4_FIELD_ENCODER == 16);
    CHECK(AG4_FIELD_BPM == 17);
    CHECK(AG4_FIELD_ISRC == 18);
    CHECK(AG4_FIELD_COMPILATION == 19);
    CHECK(AG4_FIELD_RATING == 20);
    CHECK(AG4_FIELD_REPLAYGAIN_TRACK == 21);
    CHECK(AG4_FIELD_REPLAYGAIN_ALBUM == 22);
}

TEST_CASE("tags model: picture types 0 to 20 and the image formats") {
    CHECK(AG4_PICTURE_OTHER == 0);
    CHECK(AG4_PICTURE_FRONT_COVER == 3);
    CHECK(AG4_PICTURE_BACK_COVER == 4);
    CHECK(AG4_PICTURE_PUBLISHER_LOGO == 20);
    CHECK(AG4_IMAGE_UNKNOWN == 0);
    CHECK(AG4_IMAGE_JPEG == 1);
    CHECK(AG4_IMAGE_PNG == 2);
    CHECK(AG4_IMAGE_GIF == 3);
    CHECK(AG4_IMAGE_BMP == 4);
    CHECK(AG4_IMAGE_TIFF == 5);
    CHECK(AG4_IMAGE_WEBP == 6);
    CHECK(AG4_IMAGE_AVIF == 7);
    CHECK(AG4_IMAGE_HEIF == 8);
    CHECK(AG4_IMAGE_LINK == 9);
    CHECK(static_cast<int>(PictureType::PublisherLogo) == 20);
    CHECK(static_cast<int>(Field::ReplayGainAlbum) == 22);
    CHECK(static_cast<int>(TagType::Id3v2InContainer) == 18);
}

namespace {

// A model with two tags: an ID3v2 tag at 0..1000 with a text item, a picture item and a chapter that has a sub-item, and an ID3v1 tag at the end.
FileModel sample() {
    FileModel m;
    TagInstance id3;
    id3.type = TagType::Id3v2_4;
    id3.position = TagPosition::Start;
    id3.range = {0, 1000};
    Item title;
    title.key = "TIT2";
    title.kind = ItemKind::Text;
    title.raw = {10, 30};
    Item picture;
    picture.key = "APIC";
    picture.kind = ItemKind::Picture;
    picture.raw = {40, 500};
    picture.payload = ByteRange{80, 460};
    Item chapter;
    chapter.key = "CHAP";
    chapter.kind = ItemKind::Chapter;
    chapter.raw = {540, 100};
    Item sub;
    sub.key = "TIT2";
    sub.kind = ItemKind::Text;
    sub.raw = {580, 20};
    chapter.children.push_back(sub);
    id3.items = {title, picture, chapter};
    TagInstance v1;
    v1.type = TagType::Id3v1;
    v1.position = TagPosition::End;
    v1.range = {9872, 128};
    Item v1title;
    v1title.key = "TITLE";
    v1title.kind = ItemKind::Text;
    v1title.raw = {9875, 30};
    v1.items = {v1title};
    m.tags = {id3, v1};
    PictureInfo p;
    p.type = PictureType::FrontCover;
    p.mime = "image/jpeg";
    p.data = {80, 460};
    p.tag_index = 0;
    p.item_index = 1;
    m.pictures = {p};
    return m;
}

}  // namespace

TEST_CASE("tags model: assign_ids gives one counter in file order, children after their parent, pictures last") {
    FileModel m = sample();
    assign_ids(m);
    CHECK(m.tags[0].id == 1);
    CHECK(m.tags[0].items[0].id == 2);
    CHECK(m.tags[0].items[1].id == 3);
    CHECK(m.tags[0].items[2].id == 4);
    CHECK(m.tags[0].items[2].children[0].id == 5);
    CHECK(m.tags[1].id == 6);
    CHECK(m.tags[1].items[0].id == 7);
    CHECK(m.pictures[0].id == 8);
    CHECK(m.pictures[0].tag_id == 1);
    CHECK(m.pictures[0].item_id == 3);
    // the same model gets the same IDs again (they depend on nothing but the model)
    FileModel again = sample();
    assign_ids(again);
    CHECK(again.pictures[0].id == m.pictures[0].id);
}

TEST_CASE("tags model: tags_consistent checks the ranges and the references of the pictures") {
    FileModel m = sample();
    assign_ids(m);
    CHECK(tags_consistent(m, 10000));

    FileModel outside = m;
    outside.tags[1].range = {9900, 128};   // past the end of the file
    CHECK_FALSE(tags_consistent(outside, 10000));

    FileModel item_out = m;
    item_out.tags[0].items[0].raw = {990, 30};   // leaves its tag
    CHECK_FALSE(tags_consistent(item_out, 10000));

    FileModel child_out = m;
    child_out.tags[0].items[2].children[0].raw = {630, 20};   // leaves its parent
    CHECK_FALSE(tags_consistent(child_out, 10000));

    FileModel bad_picture = m;
    bad_picture.pictures[0].item_index = 0;   // not a picture item
    CHECK_FALSE(tags_consistent(bad_picture, 10000));

    FileModel not_a_picture = m;
    not_a_picture.pictures[0].item_index = 2;   // the chapter: its range holds the data, but it is no picture item
    not_a_picture.pictures[0].data = {550, 20};
    CHECK_FALSE(tags_consistent(not_a_picture, 10000));

    FileModel data_out = m;
    data_out.pictures[0].data = {80, 500};   // the data leave the item
    CHECK_FALSE(tags_consistent(data_out, 10000));

    FileModel linked = m;
    linked.pictures[0].linked = true;   // a linked picture has no data in the file: only the reference is checked
    linked.pictures[0].data = {};
    CHECK(tags_consistent(linked, 10000));

    FileModel overlap = m;
    overlap.tags[1].range = {900, 200};   // overlaps the first tag
    overlap.tags[1].items[0].raw = {900, 10};
    CHECK_FALSE(tags_consistent(overlap, 10000));
}

TEST_CASE("tags model: a picture inside a chapter is found depth-first") {
    FileModel m = sample();
    Item& sub = m.tags[0].items[2].children[0];   // the subframe of the chapter becomes a picture
    sub.kind = ItemKind::Picture;
    sub.key = "APIC";
    PictureInfo inner;
    inner.type = PictureType::Artist;
    inner.data = {585, 10};
    inner.tag_index = 0;
    inner.item_index = 3;   // title, picture, chapter, then the chapter's subframe
    m.pictures.push_back(inner);
    assign_ids(m);
    CHECK(m.pictures[1].item_id == m.tags[0].items[2].children[0].id);
    CHECK(m.pictures[1].item_id == 5);
    CHECK(tags_consistent(m, 10000));
}
