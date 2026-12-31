' SPDX-License-Identifier: LGPL-2.1-or-later
' AudioGenie4 for XProfan 11 or newer (32 bit): include this file and put the 32-bit ag4.dll next to the program.
'
'   $I AudioGenie4.inc
'   Var dll& = Ag4Load("ag4.dll")
'   Var song& = Ag4Open("C:\Music\song.mp3")
'   Print Ag4GetField(song&, &AG4_FIELD_TITLE)
'   Ag4SetField song&, &AG4_FIELD_TITLE, "New title"
'   Print Ag4Save(song&)
'   Ag4Close song&
'   FreeDLL dll&
'
' The procedures give a status (0: done, above 0: done with warnings, below 0: an error) in Ag4Status& and the message of the last error in Ag4Message$.
' XProfan strings are ANSI: characters outside of the code page of Windows are read as question marks.
' 64-bit numbers (IDs) are passed as two numbers, the lower half first.

' AG4-GENERATED-BEGIN (bindings/generate.py)
DEF &AG4_OK 0
DEF &AG4_OK_WITH_WARNINGS 1
DEF &AG4_NOT_FOUND $FFFFFF9C
DEF &AG4_ACCESS_DENIED $FFFFFF9B
DEF &AG4_SHARING_VIOLATION $FFFFFF9A
DEF &AG4_LOCKED $FFFFFF99
DEF &AG4_FILE_CHANGED $FFFFFF98
DEF &AG4_NOT_REGULAR_FILE $FFFFFF97
DEF &AG4_UNSUPPORTED_FORMAT $FFFFFF96
DEF &AG4_INVALID_STRUCTURE $FFFFFF95
DEF &AG4_TRUNCATED $FFFFFF94
DEF &AG4_UNSUPPORTED $FFFFFF93
DEF &AG4_ENCRYPTED $FFFFFF92
DEF &AG4_LIMIT_EXCEEDED $FFFFFF91
DEF &AG4_WORK_BUDGET_EXCEEDED $FFFFFF90
DEF &AG4_LINK_REFUSED $FFFFFF8F
DEF &AG4_IO_ERROR $FFFFFF8E
DEF &AG4_DISK_FULL $FFFFFF38
DEF &AG4_QUOTA_EXCEEDED $FFFFFF37
DEF &AG4_WRITE_FAILED $FFFFFF36
DEF &AG4_DIRECTORY_NOT_WRITABLE $FFFFFF35
DEF &AG4_READ_ONLY_FILE $FFFFFF34
DEF &AG4_HARD_LINKED $FFFFFF33
DEF &AG4_REPLACE_FAILED $FFFFFF32
DEF &AG4_REPLACE_INCOMPLETE $FFFFFF31
DEF &AG4_NEEDS_REBUILD $FFFFFF30
DEF &AG4_VERIFICATION_FAILED $FFFFFF2F
DEF &AG4_VALUE_TOO_LARGE $FFFFFF2E
DEF &AG4_VALUE_NOT_REPRESENTABLE $FFFFFF2D
DEF &AG4_INVALID_ARGUMENT $FFFFFED4
DEF &AG4_BUFFER_TOO_SMALL $FFFFFED3
DEF &AG4_WRONG_STATE $FFFFFED2
DEF &AG4_BUSY $FFFFFED1
DEF &AG4_CANCELLED $FFFFFED0
DEF &AG4_TIMEOUT $FFFFFECF
DEF &AG4_OUT_OF_MEMORY $FFFFFECE
DEF &AG4_NOT_AVAILABLE $FFFFFECD
DEF &AG4_ALREADY_EXISTS $FFFFFECC
DEF &AG4_INTERNAL $FFFFFC7C
DEF &AG4_CAP_OFD_LOCKS 1
DEF &AG4_CAP_BLOCK_CLONING 2
DEF &AG4_CAP_FORMAT_MPEG_AUDIO 1
DEF &AG4_CAP_FORMAT_WAV 2
DEF &AG4_CAP_FORMAT_RF64 4
DEF &AG4_CAP_FORMAT_RIFX 8
DEF &AG4_CAP_FORMAT_AIFF 16
DEF &AG4_CAP_FORMAT_BW64 32
DEF &AG4_CAP_FORMAT_FLAC 64
DEF &AG4_CAP_FORMAT_MP4 128
DEF &AG4_CAP_FORMAT_ASF 256
DEF &AG4_CAP_FORMAT_MONKEYS_AUDIO 512
DEF &AG4_CAP_FORMAT_WAVPACK 1024
DEF &AG4_CAP_FORMAT_OGG 2048
DEF &AG4_CAP_FORMAT_AAC 4096
DEF &AG4_CAP_FORMAT_TTA 8192
DEF &AG4_CAP_FORMAT_MUSEPACK 16384
DEF &AG4_OPT_MAX_TAG_SIZE 100
DEF &AG4_OPT_MAX_PICTURE_SIZE 101
DEF &AG4_OPT_MAX_PICTURES_PER_FILE 102
DEF &AG4_OPT_MAX_TAGS_PER_FILE 103
DEF &AG4_OPT_MAX_ITEMS_PER_TAG 104
DEF &AG4_OPT_MAX_DECOMPRESSED_PER_TAG 105
DEF &AG4_OPT_MAX_NESTING_DEPTH 106
DEF &AG4_OPT_MAX_CHAPTER_NODES 107
DEF &AG4_OPT_MAX_MEMORY_PER_HANDLE 108
DEF &AG4_OPT_MAX_SCAN_WITHOUT_STRUCTURE 109
DEF &AG4_OPT_MAX_SCAN_BYTES_PER_ANALYSIS 110
DEF &AG4_OPT_MAX_MP4_SAMPLE_RANGES 111
DEF &AG4_OPT_MAX_OGG_PAGES 112
DEF &AG4_OPT_CANCEL_AFTER_MS 113
DEF &AG4_OPT_LINKS 200
DEF &AG4_OPT_MAX_LINKED_FILE_SIZE 201
DEF &AG4_OPT_LINK_BASE_DIRECTORY 202
DEF &AG4_OPT_TEXT_FALLBACK 300
DEF &AG4_OPT_EXACT_FRAME_SCAN 301
DEF &AG4_OPT_WRITE 400
DEF &AG4_OPT_SECONDARY_TAGS 401
DEF &AG4_OPT_ID3V2_VERSION 402
DEF &AG4_OPT_ID3V2_ENCODING 403
DEF &AG4_OPT_PADDING_ID3V2 404
DEF &AG4_OPT_PADDING_MP4 405
DEF &AG4_OPT_PADDING_FLAC 406
DEF &AG4_OPT_PADDING_ASF 407
DEF &AG4_OPT_PADDING_OPUS_TAGS 408
DEF &AG4_OPT_MAX_PADDING 409
DEF &AG4_OPT_VERIFY 410
DEF &AG4_OPT_SYNC_TO_DISK 411
DEF &AG4_OPT_KEEP_MODIFICATION_TIME 412
DEF &AG4_OPT_ALLOW_BREAKING_HARD_LINKS 413
DEF &AG4_OPT_LOCK_TIMEOUT_MS 414
DEF &AG4_OPT_ALIGN_FOR_BLOCK_CLONING 415
DEF &AG4_OPT_PADDING_RIFF 416
DEF &AG4_OPT_READ_BLOCK_SIZE 500
DEF &AG4_OPT_COPY_BLOCK_SIZE 501
DEF &AG4_OPT_USE_BLOCK_CLONING 502
DEF &AG4_OPT_BATCH_THREADS 503
DEF &AG4_OPT_DIGEST_ALGORITHM 600
DEF &AG4_OPT_LOG_LEVEL 601
DEF &AG4_OPT_TAGS_MP3_READ 700
DEF &AG4_OPT_TAGS_MP3_WRITE 701
DEF &AG4_OPT_TAGS_MP3_REMOVE 702
DEF &AG4_OPT_TAGS_AAC_READ 710
DEF &AG4_OPT_TAGS_AAC_WRITE 711
DEF &AG4_OPT_TAGS_AAC_REMOVE 712
DEF &AG4_OPT_TAGS_APE_READ 720
DEF &AG4_OPT_TAGS_APE_WRITE 721
DEF &AG4_OPT_TAGS_APE_REMOVE 722
DEF &AG4_OPT_TAGS_WAVPACK_READ 730
DEF &AG4_OPT_TAGS_WAVPACK_WRITE 731
DEF &AG4_OPT_TAGS_WAVPACK_REMOVE 732
DEF &AG4_OPT_TAGS_FLAC_READ 740
DEF &AG4_OPT_TAGS_FLAC_WRITE 741
DEF &AG4_OPT_TAGS_FLAC_REMOVE 742
DEF &AG4_OPT_TAGS_OGG_READ 750
DEF &AG4_OPT_TAGS_OGG_WRITE 751
DEF &AG4_OPT_TAGS_OGG_REMOVE 752
DEF &AG4_OPT_TAGS_WAV_READ 760
DEF &AG4_OPT_TAGS_WAV_WRITE 761
DEF &AG4_OPT_TAGS_WAV_REMOVE 762
DEF &AG4_OPT_TAGS_AIFF_READ 770
DEF &AG4_OPT_TAGS_AIFF_WRITE 771
DEF &AG4_OPT_TAGS_AIFF_REMOVE 772
DEF &AG4_OPT_TAGS_MP4_READ 780
DEF &AG4_OPT_TAGS_MP4_WRITE 781
DEF &AG4_OPT_TAGS_MP4_REMOVE 782
DEF &AG4_OPT_TAGS_ASF_READ 790
DEF &AG4_OPT_TAGS_ASF_WRITE 791
DEF &AG4_OPT_TAGS_ASF_REMOVE 792
DEF &AG4_OPT_TAGS_TTA_READ 800
DEF &AG4_OPT_TAGS_TTA_WRITE 801
DEF &AG4_OPT_TAGS_TTA_REMOVE 802
DEF &AG4_OPT_TAGS_MUSEPACK_READ 810
DEF &AG4_OPT_TAGS_MUSEPACK_WRITE 811
DEF &AG4_OPT_TAGS_MUSEPACK_REMOVE 812
DEF &AG4_LINKS_OFF 1
DEF &AG4_LINKS_LOCAL_FILES 2
DEF &AG4_LINKS_ANY 3
DEF &AG4_TEXT_FALLBACK_WINDOWS1252 1
DEF &AG4_TEXT_FALLBACK_LATIN1 2
DEF &AG4_TEXT_FALLBACK_UTF8_STRICT 3
DEF &AG4_WRITE_AUTO 1
DEF &AG4_WRITE_ALWAYS_REBUILD 2
DEF &AG4_WRITE_IN_PLACE_ONLY 3
DEF &AG4_SECONDARY_SYNC_EXISTING 1
DEF &AG4_SECONDARY_LEAVE 2
DEF &AG4_SECONDARY_REMOVE 3
DEF &AG4_ID3V2_LATIN1 1
DEF &AG4_ID3V2_UTF16 2
DEF &AG4_ID3V2_UTF16BE 3
DEF &AG4_ID3V2_UTF8 4
DEF &AG4_VERIFY_FULL 1
DEF &AG4_VERIFY_STRUCTURE 2
DEF &AG4_DIGEST_FROM_CONFIG 0
DEF &AG4_DIGEST_MD5 1
DEF &AG4_DIGEST_SHA256 2
DEF &AG4_DIGEST_XXHASH3_128 3
DEF &AG4_LOG_OFF 0
DEF &AG4_LOG_ERROR 1
DEF &AG4_LOG_WARNING 2
DEF &AG4_LOG_INFO 3
DEF &AG4_LOG_DEBUG 4
DEF &AG4_CONTAINER_UNKNOWN 0
DEF &AG4_CONTAINER_MPEG_AUDIO 1
DEF &AG4_CONTAINER_MP4 2
DEF &AG4_CONTAINER_FLAC 3
DEF &AG4_CONTAINER_OGG 4
DEF &AG4_CONTAINER_WAV 5
DEF &AG4_CONTAINER_RF64 6
DEF &AG4_CONTAINER_RIFX 7
DEF &AG4_CONTAINER_ASF 8
DEF &AG4_CONTAINER_MONKEYS_AUDIO 9
DEF &AG4_CONTAINER_WAVPACK 10
DEF &AG4_CONTAINER_TTA 11
DEF &AG4_CONTAINER_MUSEPACK 12
DEF &AG4_CONTAINER_AAC_ADTS 13
DEF &AG4_CONTAINER_AAC_ADIF 14
DEF &AG4_CONTAINER_AIFF 15
DEF &AG4_CONTAINER_BW64 16
DEF &AG4_CODEC_UNKNOWN 0
DEF &AG4_CODEC_OTHER 1
DEF &AG4_CODEC_MP1 2
DEF &AG4_CODEC_MP2 3
DEF &AG4_CODEC_MP3 4
DEF &AG4_CODEC_AAC 5
DEF &AG4_CODEC_ALAC 6
DEF &AG4_CODEC_FLAC 7
DEF &AG4_CODEC_VORBIS 8
DEF &AG4_CODEC_OPUS 9
DEF &AG4_CODEC_PCM 10
DEF &AG4_CODEC_PCM_FLOAT 11
DEF &AG4_CODEC_ALAW 12
DEF &AG4_CODEC_MULAW 13
DEF &AG4_CODEC_ADPCM 14
DEF &AG4_CODEC_AC3 15
DEF &AG4_CODEC_WMA 16
DEF &AG4_CODEC_WMA_PRO 17
DEF &AG4_CODEC_WMA_LOSSLESS 18
DEF &AG4_CODEC_APE 19
DEF &AG4_CODEC_WAVPACK 20
DEF &AG4_CODEC_TTA 21
DEF &AG4_CODEC_MUSEPACK 22
DEF &AG4_CODEC_EAC3 23
DEF &AG4_CODEC_SPEEX 24
DEF &AG4_CHANNEL_MODE_UNKNOWN 0
DEF &AG4_CHANNEL_MODE_MONO 1
DEF &AG4_CHANNEL_MODE_STEREO 2
DEF &AG4_CHANNEL_MODE_JOINT_STEREO 3
DEF &AG4_CHANNEL_MODE_DUAL_CHANNEL 4
DEF &AG4_CHANNEL_MODE_MULTICHANNEL 5
DEF &AG4_TAG_NONE 0
DEF &AG4_TAG_ID3V1 1
DEF &AG4_TAG_ID3V2_2 2
DEF &AG4_TAG_ID3V2_3 3
DEF &AG4_TAG_ID3V2_4 4
DEF &AG4_TAG_APE1 5
DEF &AG4_TAG_APE2 6
DEF &AG4_TAG_LYRICS3V1 7
DEF &AG4_TAG_LYRICS3V2 8
DEF &AG4_TAG_VORBIS_COMMENT 9
DEF &AG4_TAG_MP4_ILST 10
DEF &AG4_TAG_ASF_CONTENT 11
DEF &AG4_TAG_ASF_EXTENDED 12
DEF &AG4_TAG_ASF_METADATA_LIBRARY 13
DEF &AG4_TAG_RIFF_INFO 14
DEF &AG4_TAG_RIFF_BEXT 15
DEF &AG4_TAG_RIFF_CART 16
DEF &AG4_TAG_RIFF_DISP 17
DEF &AG4_TAG_ID3V2_IN_CONTAINER 18
DEF &AG4_TAG_AIFF_TEXT 19
DEF &AG4_TAG_FLAC_PICTURES 20
DEF &AG4_TAG_MP4_MDTA 21
DEF &AG4_TAG_MP4_UDTA 22
DEF &AG4_TAG_3GPP_ASSET 23
DEF &AG4_TAG_MP4_CHAPTERS 24
DEF &AG4_TAG_ASF_METADATA 25
DEF &AG4_TAG_MUSEPACK_CHAPTERS 26
DEF &AG4_TAG_MUSEPACK_GAIN 27
DEF &AG4_TAG_POSITION_UNKNOWN 0
DEF &AG4_TAG_POSITION_START 1
DEF &AG4_TAG_POSITION_END 2
DEF &AG4_TAG_POSITION_INSIDE 3
DEF &AG4_FIELD_NONE 0
DEF &AG4_FIELD_TITLE 1
DEF &AG4_FIELD_ARTIST 2
DEF &AG4_FIELD_ALBUM 3
DEF &AG4_FIELD_ALBUM_ARTIST 4
DEF &AG4_FIELD_COMPOSER 5
DEF &AG4_FIELD_GENRE 6
DEF &AG4_FIELD_YEAR 7
DEF &AG4_FIELD_DATE 8
DEF &AG4_FIELD_TRACK 9
DEF &AG4_FIELD_TRACK_TOTAL 10
DEF &AG4_FIELD_DISC 11
DEF &AG4_FIELD_DISC_TOTAL 12
DEF &AG4_FIELD_COMMENT 13
DEF &AG4_FIELD_LYRICS 14
DEF &AG4_FIELD_COPYRIGHT 15
DEF &AG4_FIELD_ENCODER 16
DEF &AG4_FIELD_BPM 17
DEF &AG4_FIELD_ISRC 18
DEF &AG4_FIELD_COMPILATION 19
DEF &AG4_FIELD_RATING 20
DEF &AG4_FIELD_REPLAYGAIN_TRACK 21
DEF &AG4_FIELD_REPLAYGAIN_ALBUM 22
DEF &AG4_PICTURE_OTHER 0
DEF &AG4_PICTURE_FILE_ICON_32 1
DEF &AG4_PICTURE_OTHER_FILE_ICON 2
DEF &AG4_PICTURE_FRONT_COVER 3
DEF &AG4_PICTURE_BACK_COVER 4
DEF &AG4_PICTURE_LEAFLET 5
DEF &AG4_PICTURE_MEDIA 6
DEF &AG4_PICTURE_LEAD_ARTIST 7
DEF &AG4_PICTURE_ARTIST 8
DEF &AG4_PICTURE_CONDUCTOR 9
DEF &AG4_PICTURE_BAND 10
DEF &AG4_PICTURE_COMPOSER 11
DEF &AG4_PICTURE_LYRICIST 12
DEF &AG4_PICTURE_RECORDING_LOCATION 13
DEF &AG4_PICTURE_DURING_RECORDING 14
DEF &AG4_PICTURE_DURING_PERFORMANCE 15
DEF &AG4_PICTURE_SCREEN_CAPTURE 16
DEF &AG4_PICTURE_BRIGHT_FISH 17
DEF &AG4_PICTURE_ILLUSTRATION 18
DEF &AG4_PICTURE_BAND_LOGO 19
DEF &AG4_PICTURE_PUBLISHER_LOGO 20
DEF &AG4_IMAGE_UNKNOWN 0
DEF &AG4_IMAGE_JPEG 1
DEF &AG4_IMAGE_PNG 2
DEF &AG4_IMAGE_GIF 3
DEF &AG4_IMAGE_BMP 4
DEF &AG4_IMAGE_TIFF 5
DEF &AG4_IMAGE_WEBP 6
DEF &AG4_IMAGE_AVIF 7
DEF &AG4_IMAGE_HEIF 8
DEF &AG4_IMAGE_LINK 9
DEF &AG4_STATE_ANALYZED 1
DEF &AG4_STATE_MODIFIED 2
DEF &AG4_STATE_SAVING 3
DEF &AG4_STATE_INVALID 4
DEF &AG4_ITEM_TEXT 1
DEF &AG4_ITEM_URL 2
DEF &AG4_ITEM_COMMENT 3
DEF &AG4_ITEM_LYRICS 4
DEF &AG4_ITEM_PICTURE 5
DEF &AG4_ITEM_NUMBER 6
DEF &AG4_ITEM_BINARY 7
DEF &AG4_ITEM_CHAPTER 8
DEF &AG4_ITEM_OPAQUE 9
DEF &AG4_ENCODING_LATIN1 1
DEF &AG4_ENCODING_WINDOWS1252 2
DEF &AG4_ENCODING_UTF16 3
DEF &AG4_ENCODING_UTF16BE 4
DEF &AG4_ENCODING_UTF8 5
DEF &AG4_ENCODING_FALLBACK 6
DEF &AG4_TRANSFORM_UNSYNC 1
DEF &AG4_TRANSFORM_ZLIB 2
DEF &AG4_TRANSFORM_BASE64 4
DEF &AG4_TRANSFORM_OGG_PAGES 8
DEF &AG4_VALUE_BYTES 1
DEF &AG4_VALUE_RAW 2
DEF &AG4_ITEM_KEY 1
DEF &AG4_ITEM_DESCRIPTION 2
DEF &AG4_ITEM_LANGUAGE 3
DEF &AG4_ITEM_MIME 4
DEF &AG4_PICTURE_TEXT_MIME 1
DEF &AG4_PICTURE_TEXT_DESCRIPTION 2
DEF &AG4_PICTURE_TEXT_LINK 3
DEF &AG4_SAVE_NONE 0
DEF &AG4_SAVE_IN_PLACE 1
DEF &AG4_SAVE_REBUILD 2
DEF &AG4_DIGEST_SCHEME 1

' The functions of ag4.h with their parameters.  ImportDLL makes them available.  &: a number or an address; lo&, hi&: the two halves of a 64-bit number.
' ag4_status_name(status&)
' ag4_error_get(e&, out&)
' ag4_error_message(e&, buf&, buf_size&, needed&)
' ag4_error_structure_path(e&, buf&, buf_size&, needed&)
' ag4_error_warning(e&, index&, buf&, buf_size&, needed&)
' ag4_error_free(e&)
' ag4_version()
' ag4_abi_version()
' ag4_capabilities(out&)
' ag4_config_create(out&, err&)
' ag4_config_set_int(config&, option&, value_lo&, value_hi&, err&)
' ag4_config_set_string(config&, option&, value_utf8&, err&)
' ag4_config_get_int(config&, option&, value&, err&)
' ag4_config_get_string(config&, option&, buf&, buf_size&, needed&, err&)
' ag4_config_set_log_callback(config&, fn&, user&, err&)
' ag4_config_load(config&, text_utf8&, length&, err&)
' ag4_config_save(config&, buf&, buf_size&, needed&, err&)
' ag4_config_free(config&)
' ag4_close(file&)
' ag4_get_state(file&, state&)
' ag4_get_config(file&, copy&, err&)
' ag4_set_tag_rules(file&, config&, err&)
' ag4_recover(directory_utf8&, options&, err&)
' ag4_probe(path_utf8&, options&, out&, err&)
' ag4_open(path_utf8&, options&, out&, err&)
' ag4_open_w(path_utf16&, options&, out&, err&)
' ag4_get_identity(file&, out&, err&)
' ag4_get_audio_properties(file&, out&, err&)
' ag4_get_diagnostics(file&, buf&, buf_size&, needed&, err&)
' ag4_get_audio_ranges(file&, options&, pairs&, max_pairs&, count&, err&)
' ag4_get_field(file&, field&, buf&, buf_size&, needed&, err&)
' ag4_get_field_count(file&, field&, count&, err&)
' ag4_get_field_value(file&, field&, index&, buf&, buf_size&, needed&, err&)
' ag4_get_field_tag(file&, field&, tag_id&, err&)
' ag4_get_named_field(file&, name_utf8&, buf&, buf_size&, needed&, err&)
' ag4_get_named_field_count(file&, name_utf8&, count&, err&)
' ag4_get_named_field_value(file&, name_utf8&, index&, buf&, buf_size&, needed&, err&)
' ag4_get_edited_field(file&, field&, buf&, buf_size&, needed&, err&)
' ag4_get_edited_named_field(file&, name_utf8&, buf&, buf_size&, needed&, err&)
' ag4_get_tag_field(file&, tag_id_lo&, tag_id_hi&, field&, buf&, buf_size&, needed&, err&)
' ag4_get_tag_field_count(file&, tag_id_lo&, tag_id_hi&, field&, count&, err&)
' ag4_get_tag_field_value(file&, tag_id_lo&, tag_id_hi&, field&, index&, buf&, buf_size&, needed&, err&)
' ag4_list_tags(file&, tag_ids&, max&, count&, err&)
' ag4_get_tag_info(file&, tag_id_lo&, tag_id_hi&, out&, err&)
' ag4_remove_tag(file&, tag_id_lo&, tag_id_hi&, err&)
' ag4_add_tag(file&, tag_type&, tag_id&, err&)
' ag4_set_tag_field(file&, tag_id_lo&, tag_id_hi&, field&, value_utf8&, err&)
' ag4_remove_tag_field(file&, tag_id_lo&, tag_id_hi&, field&, err&)
' ag4_set_item_text(file&, tag_id_lo&, tag_id_hi&, key_utf8&, description_utf8&, language&, value_utf8&, item_id&, err&)
' ag4_set_item_bytes(file&, tag_id_lo&, tag_id_hi&, key_utf8&, description_utf8&, value&, size&, item_id&, err&)
' ag4_append_item_text(file&, item_id_lo&, item_id_hi&, value_utf8&, err&)
' ag4_replace_item_text(file&, item_id_lo&, item_id_hi&, value_utf8&, err&)
' ag4_remove_item(file&, item_id_lo&, item_id_hi&, err&)
' ag4_list_items(file&, tag_id_lo&, tag_id_hi&, item_ids&, max&, count&, err&)
' ag4_list_child_items(file&, item_id_lo&, item_id_hi&, item_ids&, max&, count&, err&)
' ag4_get_item_info(file&, item_id_lo&, item_id_hi&, out&, err&)
' ag4_get_item_string(file&, item_id_lo&, item_id_hi&, which&, buf&, buf_size&, needed&, err&)
' ag4_get_item_text(file&, item_id_lo&, item_id_hi&, index&, buf&, buf_size&, needed&, err&)
' ag4_get_item_number(file&, item_id_lo&, item_id_hi&, index&, value&, err&)
' ag4_read_item_value(file&, item_id_lo&, item_id_hi&, options&, buf&, buf_size&, needed&, value_type&, err&)
' ag4_list_pictures(file&, picture_ids&, max&, count&, err&)
' ag4_get_picture_info(file&, picture_id_lo&, picture_id_hi&, out&, err&)
' ag4_get_picture_string(file&, picture_id_lo&, picture_id_hi&, which&, buf&, buf_size&, needed&, err&)
' ag4_read_picture(file&, picture_id_lo&, picture_id_hi&, options&, buf&, buf_size&, needed&, err&)
' ag4_add_picture(file&, tag_id_lo&, tag_id_hi&, picture_type&, description_utf8&, data&, size&, picture_id&, err&)
' ag4_add_picture_as(file&, tag_id_lo&, tag_id_hi&, picture_type&, mime_type&, description_utf8&, width&, height&, depth&, colors&, data&, size&, picture_id&, err&)
' ag4_remove_picture(file&, picture_id_lo&, picture_id_hi&, err&)
' ag4_set_field(file&, field&, value_utf8&, err&)
' ag4_remove_field(file&, field&, err&)
' ag4_set_named_field(file&, name_utf8&, value_utf8&, err&)
' ag4_remove_named_field(file&, name_utf8&, err&)
' ag4_has_changes(file&, changed&)
' ag4_discard_changes(file&, err&)
' ag4_save_changes(file&, options&, report&, err&)
' ag4_get_save_messages(file&, buf&, buf_size&, needed&, err&)
' ag4_audio_digest(file&, algorithm&, options&, out&, out_size&, scheme&, err&)
' ag4_batch_analyze(paths_utf8&, count&, options&, files&, statuses&, err&)
' ag4_decode_text(bytes&, size&, encoding&, buf&, buf_size&, needed&, err&)

' The structures of ag4.h: the byte positions of their fields in a 32-bit program.
' ag4_error_info (24 bytes): struct_size 0, status 4, file_position 8, warning_count 16, reserved 20
' ag4_capabilities_info (16 bytes): struct_size 0, flags 4, formats 8, reserved 12
' ag4_io (24 bytes): struct_size 0, reserved 4, user 8, size 12, read_at 16, extension_hint 20
' ag4_identity (32 bytes): struct_size 0, container 4, codec 8, confidence 12, raw_codec_id 16, version 20, layer 24, profile 28
' ag4_call_options (24 bytes): struct_size 0, reserved 4, config 8, io 12, progress 16, user 20
' ag4_audio_properties (88 bytes): struct_size 0, sample_rate 4, channels 8, channel_mode 12, speaker_mask 16, bits_per_sample 20, bitrate_nominal 24, bitrate_average 28, vbr 32, samples_exact 36, encoder_delay 40, encoder_padding 44, samples 48, duration_ms 56, audio_start 64, audio_end 72, rate_multiplier 80, reserved 84
' ag4_tag_info (48 bytes): struct_size 0, type 4, position 8, version_major 12, version_minor 16, damaged 20, item_count 24, picture_count 28, offset 32, length 40
' ag4_item_info (72 bytes): struct_size 0, kind 4, encoding 8, transform 12, text_count 16, number_count 20, child_count 24, value_type 28, tag_id 32, parent_id 40, raw_offset 48, raw_length 56, value_size 64
' ag4_picture_info (56 bytes): struct_size 0, type 4, image_format 8, width 12, height 16, depth 20, linked 24, reserved 28, tag_id 32, item_id 40, size 48
' ag4_save_report (24 bytes): struct_size 0, strategy 4, bytes_written 8, warning_count 16, info_count 20
' AG4-GENERATED-END

Declare Ag4Status&, Ag4Message$

Proc Ag4Load
  Parameters dll$
  Declare handle&
  handle& = ImportDLL(dll$, "")
  Return handle&
EndProc

' An ANSI text as UTF-8.  Pass Addr(text$).
Proc Ag4Utf8
  Parameters text$
  Case text$ = "" : Return ""
  Declare wide#, utf#, size&, result$
  size& = Len(text$) + 1
  Dim wide#, size& * 2
  Dim utf#, size& * 3
  External("kernel32", "MultiByteToWideChar", 0, 0, Addr(text$), -1, wide#, size&)
  External("kernel32", "WideCharToMultiByte", 65001, 0, wide#, -1, utf#, size& * 3, 0, 0)
  result$ = String$(utf#, 0)
  Dispose wide#
  Dispose utf#
  Return result$
EndProc

' The UTF-8 text at an address as ANSI, size& bytes with the terminating zero.
Proc Ag4Ansi
  Parameters address&, size&
  Case size& < 2 : Return ""
  Declare wide#, ansi#, result$
  Dim wide#, size& * 2
  Dim ansi#, size& * 2
  External("kernel32", "MultiByteToWideChar", 65001, 0, address&, -1, wide#, size&)
  External("kernel32", "WideCharToMultiByte", 0, 0, wide#, -1, ansi#, size& * 2, 0, 0)
  result$ = String$(ansi#, 0)
  Dispose wide#
  Dispose ansi#
  Return result$
EndProc

' Keeps the status and the message of a call and frees its error object.
Proc Ag4Check
  Parameters status&, error&
  Declare text#, needed#
  Ag4Status& = status&
  Ag4Message$ = ""
  If error& <> 0
    If status& < 0
      Dim needed#, 4
      Dim text#, 4096
      Long needed#, 0 = 0
      Case ag4_error_message(error&, text#, 4096, needed#) >= 0 : Ag4Message$ = Ag4Ansi(Addr(text#), Long(needed#, 0))
      Dispose text#
      Dispose needed#
    EndIf
    ag4_error_free(error&)
  EndIf
  Return status&
EndProc

' Opens a file and returns its handle, 0 for an error.
Proc Ag4Open
  Parameters path$
  Declare out#, utf$, status&, file&
  Dim out#, 8
  Long out#, 0 = 0
  Long out#, 4 = 0
  utf$ = Ag4Utf8(path$)
  status& = ag4_open(Addr(utf$), 0, Addr(out#), Addr(out#) + 4)
  file& = Long(out#, 0)
  Ag4Check status&, Long(out#, 4)
  Dispose out#
  Return file&
EndProc

Proc Ag4Close
  Parameters file&
  Return ag4_close(file&)
EndProc

' The value of a field (&AG4_FIELD_TITLE, ...); empty when there is none: then Ag4Status& is &AG4_NOT_FOUND.
Proc Ag4GetField
  Parameters file&, field&
  Declare out#, text#, status&, size&, result$
  Dim out#, 8
  Long out#, 0 = 0
  Long out#, 4 = 0
  status& = ag4_get_field(file&, field&, 0, 0, Addr(out#), Addr(out#) + 4)
  Ag4Check status&, Long(out#, 4)
  If status& >= 0
    size& = Long(out#, 0)
    Dim text#, size&
    Long out#, 4 = 0
    status& = ag4_get_field(file&, field&, text#, size&, Addr(out#), Addr(out#) + 4)
    Ag4Check status&, Long(out#, 4)
    Case status& >= 0 : result$ = Ag4Ansi(Addr(text#), size&)
    Dispose text#
  EndIf
  Dispose out#
  Return result$
EndProc

Proc Ag4SetField
  Parameters file&, field&, value$
  Declare out#, utf$, status&
  Dim out#, 4
  Long out#, 0 = 0
  utf$ = Ag4Utf8(value$)
  status& = ag4_set_field(file&, field&, Addr(utf$), out#)
  Ag4Check status&, Long(out#, 0)
  Dispose out#
  Return status&
EndProc

Proc Ag4RemoveField
  Parameters file&, field&
  Declare out#, status&
  Dim out#, 4
  Long out#, 0 = 0
  status& = ag4_remove_field(file&, field&, out#)
  Ag4Check status&, Long(out#, 0)
  Dispose out#
  Return status&
EndProc

' A number of the audio properties by its byte position (see ag4_audio_properties above): 4 is the sample rate, 8 the channels, 56 the milliseconds.
Proc Ag4GetAudioNumber
  Parameters file&, position&
  Declare info#, out#, status&, result&
  Dim info#, 88
  Dim out#, 4
  Clear info#
  Long info#, 0 = 88
  Long out#, 0 = 0
  status& = ag4_get_audio_properties(file&, info#, out#)
  Ag4Check status&, Long(out#, 0)
  Case status& >= 0 : result& = Long(info#, position&)
  Dispose info#
  Dispose out#
  Return result&
EndProc

' Writes the changes and returns the status.  The audio data stay as they are.
Proc Ag4Save
  Parameters file&
  Declare report#, out#, status&
  Dim report#, 24
  Dim out#, 4
  Clear report#
  Long report#, 0 = 24
  Long out#, 0 = 0
  status& = ag4_save_changes(file&, 0, report#, out#)
  Ag4Check status&, Long(out#, 0)
  Dispose report#
  Dispose out#
  Return status&
EndProc
