// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/asf_reader.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "core/checked.hpp"
#include "formats/asf_object.hpp"
#include "formats/container_tags.hpp"
#include "formats/tag_extents.hpp"
#include "io/block_cache.hpp"
#include "tags/asf_attributes.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ag4 {
namespace {

constexpr uint64_t kHundredNs = 10000000;   // 100 ns units per second

const char* object_name(const AsfGuid& g) {
    if (g == asf_id::kHeader) return "Header Object";
    if (g == asf_id::kData) return "Data Object";
    if (g == asf_id::kSimpleIndex) return "Simple Index Object";
    if (g == asf_id::kIndex) return "Index Object";
    if (g == asf_id::kMediaObjectIndex) return "Media Object Index Object";
    if (g == asf_id::kTimecodeIndex) return "Timecode Index Object";
    if (g == asf_id::kFileProperties) return "File Properties";
    if (g == asf_id::kStreamProperties) return "Stream Properties";
    if (g == asf_id::kHeaderExtension) return "Header Extension";
    if (g == asf_id::kCodecList) return "Codec List";
    if (g == asf_id::kScriptCommand) return "Script Command";
    if (g == asf_id::kMarker) return "Marker";
    if (g == asf_id::kBitrateMutualExclusion) return "Bitrate Mutual Exclusion";
    if (g == asf_id::kErrorCorrection) return "Error Correction";
    if (g == asf_id::kContentDescription) return "Content Description";
    if (g == asf_id::kExtendedContentDescription) return "Extended Content Description";
    if (g == asf_id::kContentBranding) return "Content Branding";
    if (g == asf_id::kStreamBitrateProperties) return "Stream Bitrate Properties";
    if (g == asf_id::kContentEncryption) return "Content Encryption";
    if (g == asf_id::kExtendedContentEncryption) return "Extended Content Encryption";
    if (g == asf_id::kDigitalSignature) return "Digital Signature";
    if (g == asf_id::kPadding) return "Padding";
    if (g == asf_id::kExtendedStreamProperties) return "Extended Stream Properties";
    if (g == asf_id::kLanguageList) return "Language List";
    if (g == asf_id::kMetadata) return "Metadata";
    if (g == asf_id::kMetadataLibrary) return "Metadata Library";
    if (g == asf_id::kIndexParameters) return "Index Parameters";
    if (g == asf_id::kMediaObjectIndexParameters) return "Media Object Index Parameters";
    if (g == asf_id::kTimecodeIndexParameters) return "Timecode Index Parameters";
    if (g == asf_id::kAdvancedContentEncryption) return "Advanced Content Encryption";
    if (g == asf_id::kCompatibility) return "Compatibility";
    return nullptr;
}

bool is_protection(const AsfGuid& g) {
    return g == asf_id::kContentEncryption || g == asf_id::kExtendedContentEncryption || g == asf_id::kAdvancedContentEncryption;
}

// The header of an object and the bytes of a container that precede its children, as layout nodes: "header" for the first `fixed` bytes, the children,
// and "unused" for what the children leave of the range (charged to budget.memory).
LayoutNode container_node(Budget& budget, std::string name, ByteRange range, uint64_t fixed, Understanding state, std::vector<LayoutNode> children) {
    std::vector<LayoutNode> all;
    const uint64_t head = std::min(fixed, range.length);
    if (head > 0) all.push_back(layout_node(budget, "header", {range.offset, head}, Understanding::Understood));
    uint64_t p = range.offset + head;
    for (LayoutNode& c : children) {
        if (c.range.offset > p) all.push_back(layout_node(budget, "unused", {p, c.range.offset - p}, Understanding::Opaque));
        p = c.range.end();
        all.push_back(std::move(c));
    }
    if (p < range.end()) all.push_back(layout_node(budget, "unused", {p, range.end() - p}, Understanding::Opaque));
    return layout_node(budget, std::move(name), range, state, std::move(all));
}

class AsfReader {
public:
    AsfReader(const ByteSource& src, const ReaderOptions& options) : src_(src), options_(options), limits_(options.limits), budget_(options.limits) {}

    FileModel run();

private:
    void warn(uint64_t position, const std::string& path, std::string text) { m_.diagnostics.add(Severity::Warning, position, path, std::move(text)); }
    void info(uint64_t position, const std::string& path, std::string text) { m_.diagnostics.add(Severity::Info, position, path, std::move(text)); }
    // The payload of an object, held on budget.memory for as long as the returned buffer lives.
    HeldChunk payload(const AsfObject& o, const char* what) {
        return read_held(src_, o.payload.offset, o.payload.length, what, limits_.max_tag_size, budget_);
    }
    void problems(const AsfObject& o, const std::string& path, std::vector<std::string>& list) {
        for (std::string& p : list) warn(o.range.offset, path, std::move(p));
        list.clear();
    }

    LayoutNode header_child(const AsfObject& o);
    LayoutNode top_level_object(const AsfObject& o);
    LayoutNode header_extension(const AsfObject& o);
    LayoutNode attribute_object(const AsfObject& o, AsfAttributeObject which);
    LayoutNode stream_properties(const AsfObject& o);
    LayoutNode file_properties(const AsfObject& o);
    LayoutNode extended_stream(const AsfObject& o);
    LayoutNode plain(const AsfObject& o, Understanding state = Understanding::Understood);
    LayoutNode damaged_object(const AsfObject& o, const std::string& path, const char* what);
    LayoutNode data_object(const AsfObject& o);
    std::vector<LayoutNode> run_nodes(uint64_t begin, uint64_t end, const std::string& path, bool& complete);
    void properties();
    std::optional<AsfObject> unfinished_data_object(uint64_t at, uint64_t end, bool announce);

    const ByteSource& src_;
    const ReaderOptions& options_;
    const Limits& limits_;
    Budget budget_;
    FileModel m_;
    std::vector<std::string> languages_;
    std::optional<AsfFileProperties> file_properties_;
    std::vector<AsfStreamProperties> streams_;
    std::optional<ByteRange> audio_;       // the Data Object behind its 50 header bytes
    uint64_t data_end_ = 0;
    bool have_data_ = false;
    bool protected_ = false;
    bool in_extension_ = false;            // the children of a Header Extension Object are being read
};

LayoutNode AsfReader::plain(const AsfObject& o, Understanding state) {
    const char* n = object_name(o.guid);
    return layout_node(budget_, n ? n : "unknown object", o.range, state);
}

LayoutNode AsfReader::damaged_object(const AsfObject& o, const std::string& path, const char* what) {
    warn(o.range.offset, path, what);
    return plain(o, Understanding::Damaged);
}

LayoutNode AsfReader::file_properties(const AsfObject& o) {
    if (file_properties_) {
        warn(o.range.offset, "File Properties", "a second File Properties Object: the first one counts");
        return plain(o, Understanding::Opaque);
    }
    // the 80 fixed bytes are all the parser needs; the object may declare any size up to the file's
    const Chunk head = read_chunk(src_, o.payload.offset, static_cast<size_t>(std::min<uint64_t>(o.payload.length, kAsfFilePropertiesPayload)));
    std::vector<std::string> list;
    const std::optional<AsfFileProperties> f = parse_asf_file_properties(head.data, &list);
    problems(o, "File Properties", list);
    if (!f) return damaged_object(o, "File Properties", "the File Properties Object is shorter than 104 bytes");
    file_properties_ = *f;
    return plain(o);
}

LayoutNode AsfReader::stream_properties(const AsfObject& o) {
    const HeldChunk held = payload(o, "the Stream Properties Object");
    std::vector<std::string> list;
    const std::optional<AsfStreamProperties> s = parse_asf_stream_properties(held.chunk.data, &list);
    problems(o, "Stream Properties", list);
    if (!s) return damaged_object(o, "Stream Properties", "the Stream Properties Object does not fit its type-specific data");
    streams_.push_back(*s);
    return plain(o);
}

LayoutNode AsfReader::extended_stream(const AsfObject& o) {
    const HeldChunk held = payload(o, "the Extended Stream Properties Object");
    const std::vector<std::byte>& bytes = held.chunk.data;
    std::vector<std::string> list;
    const std::optional<AsfExtendedStream> e = parse_asf_extended_stream(bytes, &list);
    problems(o, "Extended Stream Properties", list);
    if (!e) return damaged_object(o, "Extended Stream Properties", "the Extended Stream Properties Object does not fit its name and extension lists");
    if (e->embedded.length > 0) {   // a Stream Properties Object inside it describes the stream (3.3)
        std::vector<std::string> inner;
        const std::span<const std::byte> sp(bytes.data() + e->embedded.offset + kAsfObjectHeader, static_cast<size_t>(e->embedded.length - kAsfObjectHeader));
        if (const std::optional<AsfStreamProperties> s = parse_asf_stream_properties(sp, &inner)) streams_.push_back(*s);
        for (std::string& p : inner) warn(o.payload.offset + e->embedded.offset, "Extended Stream Properties/Stream Properties", std::move(p));
    }
    return plain(o);
}

LayoutNode AsfReader::attribute_object(const AsfObject& o, AsfAttributeObject which) {
    const char* path = object_name(o.guid);
    AsfAttributesRead read;
    {
        const HeldChunk held = payload(o, "an ASF attribute object");   // held while the object is parsed
        read = read_asf_attributes(which, held.chunk.data, o.range.offset, languages_, limits_, budget_, m_.diagnostics);
    }
    add_tag(m_, TagRead{std::move(read.tag), std::move(read.pictures)}, limits_, budget_);
    const TagInstance& tag = m_.tags.back();
    // the items (their records, or for the Content Description Object their strings) in the object, and the bytes between them
    std::vector<LayoutNode> items;
    uint64_t p = o.range.offset;
    for (const Item& i : tag.items) {
        if (i.raw.offset < p || i.raw.end() > o.range.end()) continue;
        items.push_back(layout_node(budget_, i.key.empty() ? "attribute" : i.key, i.raw, i.kind == ItemKind::Opaque ? Understanding::Opaque : Understanding::Understood));
        p = i.raw.end();
    }
    const uint64_t first = items.empty() ? o.range.length : items.front().range.offset - o.range.offset;
    if (items.empty()) return layout_node(budget_, path, o.range, tag.damaged ? Understanding::Damaged : Understanding::Understood);
    return container_node(budget_, path, o.range, first, tag.damaged ? Understanding::Damaged : Understanding::Understood, std::move(items));
}

LayoutNode AsfReader::header_extension(const AsfObject& o) {
    const Chunk head = read_chunk(src_, o.payload.offset, static_cast<size_t>(std::min<uint64_t>(o.payload.length, 22)));
    std::vector<std::string> list;
    const std::optional<AsfHeaderExtension> h = parse_asf_header_extension(head.data, o.payload.length, &list);
    problems(o, "Header Extension", list);
    if (!h) return damaged_object(o, "Header Extension", "the Header Extension Object is shorter than 46 bytes");
    const uint64_t begin = o.payload.offset + h->data.offset;
    const uint64_t end = begin + h->data.length;
    bool complete = true;
    // the Language List first: the Metadata Library Object refers to it by index wherever it stands in the extension
    {
        Budget probe(limits_);
        const AsfObjectWalk w = walk_asf_objects(src_, begin, end, limits_.max_items_per_tag, probe);
        for (const AsfObject& c : w.objects)
            if (c.guid == asf_id::kLanguageList && c.problem == AsfProblem::None && languages_.empty()) {
                std::vector<std::string> lp;
                const HeldChunk held = payload(c, "the Language List Object");
                languages_ = parse_asf_language_list(held.chunk.data, budget_, &lp);
                for (std::string& p : lp) warn(c.range.offset, "Language List", std::move(p));
            }
    }
    in_extension_ = true;
    std::vector<LayoutNode> children = run_nodes(begin, end, "Header Extension", complete);
    in_extension_ = false;
    return container_node(budget_, "Header Extension", o.range, kAsfObjectHeader + 22, complete ? Understanding::Understood : Understanding::Damaged, std::move(children));
}

LayoutNode AsfReader::header_child(const AsfObject& o) {
    const AsfGuid& g = o.guid;
    if (g == asf_id::kFileProperties) return file_properties(o);
    if (g == asf_id::kStreamProperties) return stream_properties(o);
    if (g == asf_id::kHeaderExtension) {
        // the specification has the Header Extension Object as a child of the Header Object only (3.4); one inside another is out of place and not read, which
        // also bounds the nesting (each level costs 46 bytes of file)
        if (in_extension_) {
            warn(o.range.offset, "Header Extension", "a Header Extension Object inside the Header Extension Object is out of place (specification 3.4): it is skipped");
            return plain(o, Understanding::Opaque);
        }
        return header_extension(o);
    }
    if (g == asf_id::kExtendedStreamProperties) return extended_stream(o);
    if (g == asf_id::kContentDescription) return attribute_object(o, AsfAttributeObject::Content);
    if (g == asf_id::kExtendedContentDescription) return attribute_object(o, AsfAttributeObject::Extended);
    if (g == asf_id::kMetadata) return attribute_object(o, AsfAttributeObject::Metadata);
    if (g == asf_id::kMetadataLibrary) return attribute_object(o, AsfAttributeObject::Library);
    if (is_protection(g)) {
        if (!protected_) info(o.range.offset, object_name(g), "the content is protected (digital rights management): the audio cannot be decoded; the tags can be read");
        protected_ = true;
        return plain(o);
    }
    if (g == asf_id::kDigitalSignature)
        info(o.range.offset, "Digital Signature", "the file carries a digital signature over its header: a change of the header invalidates it");
    if (object_name(g) == nullptr) {
        info(o.range.offset, "unknown object", "an object of unknown type " + asf_guid_text(g) + " is skipped");
        return plain(o, Understanding::Opaque);
    }
    return plain(o);
}

// A top-level object behind the Header Object that is not the Data Object: the index objects and the objects of other kinds (specification 2.2).  It
// is not interpreted; an object that only belongs inside the header is out of place there and is skipped too.
LayoutNode AsfReader::top_level_object(const AsfObject& o) {
    const char* name = object_name(o.guid);
    if (name == nullptr) {
        info(o.range.offset, "unknown object", "a top-level object of unknown type " + asf_guid_text(o.guid) + " is skipped");
        return plain(o, Understanding::Opaque);
    }
    const bool top = o.guid == asf_id::kSimpleIndex || o.guid == asf_id::kIndex || o.guid == asf_id::kMediaObjectIndex || o.guid == asf_id::kTimecodeIndex;
    if (!top) {
        warn(o.range.offset, "file", std::string("the ") + name + " object belongs inside the Header Object (or its extension), not at the top level: it is skipped");
        return plain(o, Understanding::Opaque);
    }
    return plain(o);
}

// The objects of a run (the children of the Header Object or of the Header Extension Object) as layout nodes; a problem of the walk is a warning and a
// damaged leaf, and `complete` is false then.
std::vector<LayoutNode> AsfReader::run_nodes(uint64_t begin, uint64_t end, const std::string& path, bool& complete) {
    const AsfObjectWalk walk = walk_asf_objects(src_, begin, end, limits_.max_items_per_tag, budget_);
    std::vector<LayoutNode> nodes;
    complete = walk.complete;
    for (const AsfObject& o : walk.objects) {
        switch (o.problem) {
            case AsfProblem::None: nodes.push_back(header_child(o)); break;
            case AsfProblem::TrailingBytes:
                warn(o.range.offset, path, std::to_string(o.range.length) + " bytes at the end are too few for an object header");
                nodes.push_back(layout_node(budget_, "trailing bytes", o.range, Understanding::Opaque));
                break;
            case AsfProblem::SizeTooSmall:
                warn(o.range.offset, path, "an object declares " + std::to_string(o.declared) + " bytes (at least 24): the rest of the " + path + " is not read");
                nodes.push_back(layout_node(budget_, "damaged object", o.range, Understanding::Damaged));
                break;
            case AsfProblem::PastParent:
                warn(o.range.offset, path, "the " + std::string(object_name(o.guid) ? object_name(o.guid) : "unknown") + " object declares " + std::to_string(o.declared) +
                                               " bytes, " + std::to_string(o.range.length) + " are left: it is cut there");
                nodes.push_back(layout_node(budget_, "damaged object", o.range, Understanding::Damaged));
                break;
        }
    }
    return nodes;
}

LayoutNode AsfReader::data_object(const AsfObject& o) {
    if (have_data_) {
        warn(o.range.offset, "Data Object", "a second Data Object: the first one counts");
        return plain(o, Understanding::Opaque);
    }
    have_data_ = true;
    if (o.problem == AsfProblem::PastParent)
        warn(o.range.offset, "Data Object", "the Data Object declares " + std::to_string(o.declared) + " bytes, " + std::to_string(o.range.length) +
                                                " are left: the audio ends with the file");
    if (o.range.length < kAsfDataHeader) {
        warn(o.range.offset, "Data Object", "the Data Object is " + std::to_string(o.range.length) + " bytes, less than its 50 header bytes: no audio");
        return layout_node(budget_, "Data Object", o.range, Understanding::Damaged);
    }
    std::vector<std::string> list;
    const std::vector<std::byte> head = read_chunk(src_, o.payload.offset, 26).data;
    const std::optional<AsfDataHeader> d = parse_asf_data_header(head, &list);
    problems(o, "Data Object", list);
    if (d && file_properties_ && !file_properties_->broadcast() && d->total_packets != file_properties_->packets)
        warn(o.range.offset, "Data Object", "the Data Object counts " + std::to_string(d->total_packets) + " packets, File Properties " + std::to_string(file_properties_->packets));
    if (d && file_properties_ && d->file_id != file_properties_->file_id)
        info(o.range.offset, "Data Object", "the file ID of the Data Object differs from that of File Properties");
    audio_ = ByteRange{o.range.offset + kAsfDataHeader, o.range.length - kAsfDataHeader};
    data_end_ = o.range.end();
    std::vector<LayoutNode> parts;
    if (audio_->length > 0) parts.push_back(layout_node(budget_, "packets", *audio_, Understanding::Understood));
    return container_node(budget_, "Data Object", o.range, kAsfDataHeader, o.problem == AsfProblem::None ? Understanding::Understood : Understanding::Damaged, std::move(parts));
}

// An unfinished recording (owner, 2026-10-16, deviation 1): the Broadcast flag is set and the Data Object declares 0 or 50 bytes (the size a recorder
// leaves it at; the specification allows only 0).  The packets that follow run to the end of the file region, so the Data Object is taken to extend there.
std::optional<AsfObject> AsfReader::unfinished_data_object(uint64_t at, uint64_t end, bool announce) {
    if (!file_properties_ || !file_properties_->broadcast() || end < at || end - at < kAsfDataHeader) return std::nullopt;
    const Chunk h = read_chunk(src_, at, static_cast<size_t>(kAsfObjectHeader));
    if (h.data.size() < kAsfObjectHeader) return std::nullopt;
    AsfGuid g{};
    std::copy_n(h.data.begin(), 16, g.begin());
    if (g != asf_id::kData) return std::nullopt;
    uint64_t declared = 0;
    for (size_t i = 8; i-- > 0;) declared = (declared << 8) | static_cast<unsigned>(h.data[16 + i]);
    if (declared != 0 && declared != kAsfDataHeader) return std::nullopt;
    AsfObject o;
    o.guid = g;
    o.declared = declared;
    o.range = {at, end - at};
    o.payload = {at + kAsfObjectHeader, end - at - kAsfObjectHeader};
    if (announce) warn(at, "Data Object", "the Data Object declares " + std::to_string(declared) + " bytes with the Broadcast flag set (an unfinished recording): it is taken to extend to the end of the file");
    return o;
}

FileModel AsfReader::run() {
    const uint64_t size = src_.size();
    // Deviation 6 (owner, 2026-10-16): ID3v2 in front of the Header Object and ID3v1, APE and Lyrics3 behind the last object are read as for WAV, FLAC and MP4
    const TagExtents leading = find_leading_tags(src_, limits_, m_.diagnostics);
    const uint64_t start = leading.audio_start;
    const Chunk head = read_chunk(src_, start, static_cast<size_t>(kAsfHeaderFixed));
    std::vector<std::string> list;
    const std::optional<AsfHeaderInfo> header = parse_asf_header(head.data, &list);
    if (!header) throw Failure(AG4_UNSUPPORTED_FORMAT, "no ASF Header Object");
    if (header->size < kAsfHeaderFixed) throw Failure(AG4_INVALID_STRUCTURE, "the Header Object declares " + std::to_string(header->size) + " bytes (at least 30)", static_cast<int64_t>(start + 16));
    if (header->size > size - start)
        throw Failure(AG4_INVALID_STRUCTURE, "the Header Object declares " + std::to_string(header->size) + " bytes, the file has " + std::to_string(size - start) + " from there", static_cast<int64_t>(start + 16));
    for (std::string& p : list) warn(start, "Header Object", std::move(p));
    const uint64_t header_end = start + header->size;

    std::vector<LayoutNode> top;
    for (const TagExtent& t : leading.leading) {
        info(t.range.offset, tag_name(t.kind), std::string("the ASF specification has no place for a tag in front of the Header Object: the ") + tag_name(t.kind) + " tag is read as a deviation");
        top.push_back(add_extent_tag(m_, src_, t, TagPosition::Start, options_, budget_));
    }

    bool complete = true;
    std::vector<LayoutNode> children = run_nodes(start + kAsfHeaderFixed, header_end, "Header Object", complete);
    // the Header Object counts its children, the Header Extension Object as one (3.1)
    if (complete && children.size() != header->count)
        warn(start + 24, "Header Object", "the Header Object counts " + std::to_string(header->count) + " objects, " + std::to_string(children.size()) + " are there");
    if (!file_properties_) warn(start, "Header Object", "there is no File Properties Object");
    if (streams_.empty()) warn(start, "Header Object", "there is no Stream Properties Object");
    top.push_back(container_node(budget_, "Header Object", {start, header->size}, kAsfHeaderFixed, complete ? Understanding::Understood : Understanding::Damaged, std::move(children)));

    // The top level behind the header: the Data Object, objects of other kinds, the indexes.  The tags behind the last object are looked for where the
    // walk by the declared sizes ends (the end of the last object that fits), never inside a Data Object that fits: packet bytes that look like a tag are no
    // tag.  An unfinished recording has no end by its sizes: its Data Object extends to the tags or the end of the file.
    const bool unfinished = asf_unfinished(src_, header_end, file_properties_ && file_properties_->broadcast());
    const TagExtents behind = find_trailing_tags(src_, asf_tag_scan_start(src_, header_end, unfinished, limits_), limits_, m_.tags.size());
    const uint64_t region_end = behind.audio_end;

    if (const std::optional<AsfObject> unfinished_object = unfinished ? unfinished_data_object(header_end, region_end, true) : std::nullopt) {
        top.push_back(data_object(*unfinished_object));
    } else {
        const AsfObjectWalk walk = walk_asf_objects(src_, header_end, region_end, limits_.max_items_per_tag, budget_);
        for (const AsfObject& o : walk.objects) {
            switch (o.problem) {
                case AsfProblem::None: break;
                case AsfProblem::TrailingBytes:
                    warn(o.range.offset, "file", std::to_string(o.range.length) + " bytes at the end of the file are too few for an object header");
                    top.push_back(layout_node(budget_, "trailing bytes", o.range, Understanding::Opaque));
                    continue;
                case AsfProblem::SizeTooSmall:
                    warn(o.range.offset, "file", "an object declares " + std::to_string(o.declared) + " bytes (at least 24): the rest of the file is not read");
                    top.push_back(layout_node(budget_, "damaged object", o.range, Understanding::Damaged));
                    continue;
                case AsfProblem::PastParent:
                    if (o.guid != asf_id::kData) {
                        warn(o.range.offset, "file", "the " + std::string(object_name(o.guid) ? object_name(o.guid) : "unknown") + " object declares " + std::to_string(o.declared) +
                                                         " bytes, " + std::to_string(o.range.length) + " are left: it is cut there");
                        top.push_back(layout_node(budget_, "damaged object", o.range, Understanding::Damaged));
                        continue;
                    }
                    break;
            }
            if (o.guid == asf_id::kData) top.push_back(data_object(o));
            else top.push_back(top_level_object(o));
        }
    }
    if (!have_data_) warn(header_end, "file", "there is no Data Object");

    for (const TagExtent& t : behind.trailing) {
        info(t.range.offset, tag_name(t.kind), std::string("the ASF specification has no place for a tag behind the last object: the ") + tag_name(t.kind) + " tag is read as a deviation");
        top.push_back(add_extent_tag(m_, src_, t, TagPosition::End, options_, budget_));
    }

    properties();
    m_.layout = layout_node(budget_, "file", {0, size}, Understanding::Understood, std::move(top));
    charge_diagnostics(budget_, m_.diagnostics);
    assign_ids(m_);
    return std::move(m_);
}

// Decisions 3 and 4 of the plan: the first audio stream's WAVEFORMATEX, the duration from File Properties, the audio range.
void AsfReader::properties() {
    m_.format.container = Container::Asf;
    m_.format.codec = Codec::Unknown;
    m_.format.confidence = 100;

    const AsfStreamProperties* audio = nullptr;
    size_t audio_streams = 0;
    for (const AsfStreamProperties& s : streams_) {
        if (s.kind != AsfStreamKind::Audio || !s.audio) continue;
        if (!audio) audio = &s;
        ++audio_streams;
    }
    if (audio_streams > 1) info(0, "audio", std::to_string(audio_streams) + " audio streams: the properties are those of stream " + std::to_string(audio->number));
    {
        std::vector<uint8_t> seen;
        for (const AsfStreamProperties& s : streams_) {
            if (std::find(seen.begin(), seen.end(), s.number) != seen.end()) {
                warn(0, "Stream Properties", "the stream number " + std::to_string(s.number) + " is used twice");
                break;
            }
            seen.push_back(s.number);
        }
    }

    AudioProperties& a = m_.audio;
    if (audio) {
        const AsfAudioFormat& f = *audio->audio;
        m_.format.raw_codec_id = f.format_tag;
        switch (f.format_tag) {
            case 0x0160:
            case 0x0161: m_.format.codec = Codec::Wma; break;
            case 0x0162: m_.format.codec = Codec::WmaPro; break;
            case 0x0163: m_.format.codec = Codec::WmaLossless; break;
            default: m_.format.codec = Codec::Other; break;
        }
        a.sample_rate = f.sample_rate;
        if (f.channels > 255) {
            warn(0, "audio", "the stream has " + std::to_string(f.channels) + " channels, more than 255");
        } else {
            a.channels = static_cast<uint8_t>(f.channels);
        }
        a.mode = a.channels == 1 ? ChannelMode::Mono : (a.channels == 2 ? ChannelMode::Stereo : (a.channels > 2 ? ChannelMode::Multichannel : ChannelMode::Unknown));
        a.bits_per_sample = f.format_tag == 0x0163 ? f.bits_per_sample : 0;   // coded formats: 0 (only the lossless codec has a sample depth)
        uint32_t nominal = 0;
        if (checked_narrow(uint64_t{f.avg_bytes_per_second} * 8, nominal)) a.bitrate_nominal = nominal;
        a.vbr = true;
    } else {
        warn(0, "audio", streams_.empty() ? "there is no stream to take the audio properties from" : "there is no audio stream with a WAVEFORMATEX");
    }

    // the duration: the play duration minus the preroll (the payload presentation times and the play duration are offset by it, 3.2)
    if (file_properties_ && a.sample_rate > 0) {
        const AsfFileProperties& f = *file_properties_;
        uint64_t preroll = 0;
        const bool preroll_fits = checked_mul(f.preroll_ms, uint64_t{10000}, preroll);
        if (f.broadcast()) {
            warn(0, "File Properties", "the Broadcast flag is set: the play duration is not valid, the duration is unknown");
        } else if (f.play_duration_100ns == 0) {
            warn(0, "File Properties", "the play duration is 0: the duration is unknown");
        } else if (!preroll_fits || f.play_duration_100ns <= preroll) {
            warn(0, "File Properties", "the preroll is not below the play duration: the duration is unknown");
        } else {
            const uint64_t d = f.play_duration_100ns - preroll;
            uint64_t whole = 0;
            bool fits = checked_mul(d / kHundredNs, uint64_t{a.sample_rate}, whole);
            if (fits) {
                const uint64_t part = (d % kHundredNs) * a.sample_rate / kHundredNs;
                fits = checked_add(whole, part, a.samples);
                if (!fits) a.samples = 0;
            }
            if (!fits) warn(0, "File Properties", "the duration does not fit the sample count");
            else if (a.samples == 0) warn(0, "File Properties", "the duration is shorter than one sample");
        }
    }

    // the audio range: the Data Object behind its 50 bytes, exact (concept 8)
    m_.audio_ranges.exact = true;
    m_.audio_ranges.in_sample_order = false;
    if (audio_ && audio_->length > 0) {
        m_.audio_ranges.ranges = {*audio_};
        m_.audio_ranges.limit = data_end_;
    } else {
        m_.audio_ranges.limit = audio_ ? data_end_ : 0;
    }

    // the average bit rate: the packets of the Data Object over the duration
    if (a.samples > 0 && audio_ && audio_->length > 0 && a.sample_rate > 0) {
        uint64_t bits = 0, scaled = 0;
        if (checked_mul(audio_->length, uint64_t{8}, bits) && checked_mul(bits, uint64_t{a.sample_rate}, scaled)) {
            uint32_t rate = 0;
            if (checked_narrow(scaled / a.samples, rate)) a.bitrate_average = rate;
        }
    }
    if (a.bitrate_nominal == 0) a.bitrate_nominal = a.bitrate_average;
}

}  // namespace

bool asf_unfinished(const ByteSource& src, uint64_t header_end, bool broadcast) {
    if (!broadcast || src.size() < header_end || src.size() - header_end < kAsfDataHeader) return false;
    std::array<std::byte, kAsfObjectHeader> h{};
    read_exact(src, header_end, h);
    uint64_t declared = 0;
    for (size_t i = 8; i-- > 0;) declared = (declared << 8) | std::to_integer<uint64_t>(h[16 + i]);
    return std::equal(asf_id::kData.begin(), asf_id::kData.end(), h.begin()) && (declared == 0 || declared == kAsfDataHeader);
}

uint64_t asf_tag_scan_start(const ByteSource& src, uint64_t header_end, bool unfinished, const Limits& limits) {
    if (unfinished) return header_end;
    const auto begins = [](const AsfGuid& g, std::string_view text) { return std::equal(text.begin(), text.end(), g.begin(), [](char c, std::byte b) { return static_cast<std::byte>(c) == b; }); };
    uint64_t end = header_end;
    Budget probe(limits);
    for (const AsfObject& o : walk_asf_objects(src, header_end, src.size(), limits.max_items_per_tag, probe).objects) {
        const uint64_t left = src.size() - o.range.offset;
        if (o.problem != AsfProblem::None || begins(o.guid, "APETAGEX") || begins(o.guid, "LYRICSBEGIN") || (begins(o.guid, "TAG") && left == 128) || (begins(o.guid, "TAG+") && left == 355)) break;
        end = o.range.end();
    }
    return end;
}

FileModel read_asf(const ByteSource& original, const ReaderOptions& options) {
    std::optional<BlockCache> own_cache;
    if (!options.source_is_cached) own_cache.emplace(original, options.block_size);
    const ByteSource& src = own_cache ? static_cast<const ByteSource&>(*own_cache) : original;
    return AsfReader(src, options).run();
}

}  // namespace ag4
