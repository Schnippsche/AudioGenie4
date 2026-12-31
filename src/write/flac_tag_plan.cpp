// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/flac_tag_plan.hpp"

#include "abi/guard.hpp"
#include "tags/flac_picture.hpp"
#include "tags/vorbis_comment_write.hpp"
#include "write/around_audio_plan.hpp"
#include "write/flac_layout.hpp"
#include "write/mpeg_tag_plan.hpp"
#include "write/plan_regions.hpp"
#include "write/resolve_fields.hpp"

#include <algorithm>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace ag4 {
namespace {

constexpr uint8_t kVorbisComment = 4, kPicture = 6;

// The new tags of the block chain: a Vorbis comment and a run of PICTURE blocks (P13), at most one of each.  The new tags around the stream are those of
// around_audio_plan.hpp; every other new type is refused by the API before (P10).
struct NewTags {
    const TagEdit* comment = nullptr;
    const TagEdit* pictures = nullptr;
};

NewTags new_tags(const ResolvedEdits& edits) {
    NewTags out;
    for (const TagEdit* t : edits.tags()) {
        const TagEdit& e = *t;
        if (e.new_type == TagType::None) continue;
        if (e.new_type == TagType::VorbisComment) {
            if (out.comment) throw Failure(AG4_INTERNAL, "more than one new Vorbis comment");
            out.comment = &e;
        } else if (e.new_type == TagType::FlacPictures) {
            if (out.pictures) throw Failure(AG4_INTERNAL, "more than one new run of PICTURE blocks");
            out.pictures = &e;
        } else if (e.new_type != TagType::Id3v1 && e.new_type != TagType::Id3v2_3 && e.new_type != TagType::Id3v2_4 && !is_ape(e.new_type)) {
            throw Failure(AG4_INTERNAL, "a new tag of this type cannot be created in a FLAC file");
        }
    }
    return out;
}

// The block of a live AddPicture (P11); a withdrawn one is none (P3).  Any other change of a run is refused by the API before (P1).
std::optional<FlacContentBlock> picture_block_of(const ItemChange& c) {
    if (c.withdrawn) return std::nullopt;
    return new_flac_block(kPicture, build_flac_picture(c.picture, c.description, bytes_of(c)));
}

// The new blocks of a new run, in call order: its live AddPicture changes (P13).
std::vector<FlacContentBlock> new_run_blocks(const TagEdit& e) {
    std::vector<FlacContentBlock> out;
    for (const TagChange& change : e.changes) {
        const ItemChange* c = std::get_if<ItemChange>(&change);
        if (!c || c->op != ItemOp::AddPicture) throw Failure(AG4_INTERNAL, "a change of a new run of PICTURE blocks that is no added picture");   // the API makes none
        if (auto b = picture_block_of(*c)) out.push_back(std::move(*b));
    }
    return out;
}

// The index of the chain block that starts at `offset`.
size_t block_at(const FlacChain& chain, uint64_t offset) {
    for (size_t i = 0; i < chain.blocks.size(); ++i)
        if (chain.blocks[i].range.offset == offset) return i;
    throw Failure(AG4_INTERNAL, "the picture run of the model does not match the blocks of the FLAC chain");
}

// The changes of a run of PICTURE blocks of the model (P12): the window from the first removed block k (the end of the run when it only gains pictures) to
// the end of the run, holding the blocks of [k, last] that stay as copies, then the new blocks in call order.  nullopt when nothing live changes (only
// withdrawn adds: P20).  `all_removed`: every block goes and none comes, so the run goes as a whole (the caller's info).
struct RunChange {
    std::optional<FlacRewrite> rewrite;
    bool all_removed = false;
};

RunChange run_change(const FlacChain& chain, const TagInstance& tag, const TagEdit& e) {
    const size_t first = block_at(chain, tag.range.offset);
    size_t count = 0;
    while (first + count < chain.blocks.size() && chain.blocks[first + count].range.offset < tag.range.end()) ++count;
    if (count == 0 || chain.blocks[first + count - 1].range.end() != tag.range.end() || chain.blocks[first + count - 1].type != kPicture)
        throw Failure(AG4_INTERNAL, "the picture run of the model does not match the blocks of the FLAC chain");
    std::vector<bool> removed(count, false);
    std::vector<FlacContentBlock> adds;
    bool live = false;
    for (const TagChange& change : e.changes) {
        const ItemChange* c = std::get_if<ItemChange>(&change);
        if (!c) throw Failure(AG4_INTERNAL, "a change of the FLAC pictures");   // the API refuses the field calls (P1)
        if (c->op == ItemOp::AddPicture) {
            if (auto b = picture_block_of(*c)) {
                adds.push_back(std::move(*b));
                live = true;
            }
            continue;
        }
        if (c->op != ItemOp::Remove) throw Failure(AG4_INTERNAL, "a change of the FLAC pictures");   // P1: a picture is replaced by a removal and an add
        const auto item = std::find_if(tag.items.begin(), tag.items.end(), [&](const Item& i) { return i.id == c->target; });
        if (item == tag.items.end()) throw Failure(AG4_INTERNAL, "a target that names no picture of the run");
        size_t j = 0;
        while (j < count && !(chain.blocks[first + j].range.offset <= item->raw.offset && item->raw.offset < chain.blocks[first + j].range.end())) ++j;
        if (j == count) throw Failure(AG4_INTERNAL, "a picture of the run lies in no block of the run");
        removed[j] = true;
        live = true;
    }
    RunChange out;
    if (!live) return out;
    if (tag.damaged) throw Failure(AG4_UNSUPPORTED, "the run of PICTURE blocks is damaged: it can be removed, not changed", static_cast<int64_t>(tag.range.offset));   // rule 9
    const size_t k = static_cast<size_t>(std::find(removed.begin(), removed.end(), true) - removed.begin());
    out.all_removed = adds.empty() && std::all_of(removed.begin(), removed.end(), [](bool r) { return r; });
    FlacRewrite r{first + k, count - k, {}};
    for (size_t j = k; j < count; ++j)
        if (!removed[j]) r.blocks.push_back(copied_flac_block(first + j));
    for (FlacContentBlock& b : adds) r.blocks.push_back(std::move(b));
    out.rewrite = std::move(r);
    return out;
}

// The rewrite that removes a run of PICTURE blocks: its first block and its number of blocks, from its byte range (block headers included).
FlacRewrite picture_removal(const FlacChain& chain, const TagInstance& tag) {
    const std::vector<FlacChainBlock>& blocks = chain.blocks;
    size_t first = 0;
    while (first < blocks.size() && blocks[first].range.offset != tag.range.offset) ++first;
    size_t last = first;
    while (last < blocks.size() && blocks[last].range.end() < tag.range.end()) ++last;
    if (last == blocks.size() || blocks[last].range.end() != tag.range.end()) throw Failure(AG4_INTERNAL, "the picture run of the model does not match the blocks of the FLAC chain");
    return FlacRewrite{first, last - first + 1, {}};
}

// The rewrite that writes a VORBIS_COMMENT block with this payload over the blocks [first, first + count).
FlacRewrite comment_rewrite(size_t first, size_t count, std::vector<std::byte> body) {
    FlacRewrite r{first, count, {}};
    r.blocks.push_back(new_flac_block(kVorbisComment, std::move(body)));
    return r;
}

}  // namespace

WritePlan plan_flac_tags(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config) {
    return plan_flac_tags(model, src, resolve_flac(model, src, edits, config), config);
}

WritePlan plan_flac_tags(const FileModel& model, const ByteSource& src, const ResolvedEdits& edits, const ConfigValues& config) {
    WritePlan plan;
    plan.old_size = src.size();
    const std::vector<LayoutNode>& regions = regions_of(model, plan.old_size);
    const auto strategy = config.get_enum<WriteStrategy>(AG4_OPT_WRITE);
    const Limits limits = config.limits();
    const bool per_tag = edits.per_tag() || edits.by_rules;   // P8: without a change per tag the set is one of general fields alone, and the field path's rules hold

    const FlacChain chain = read_flac_chain(model, regions, src);
    const std::vector<FlacChainBlock>& blocks = chain.blocks;

    const NewTags fresh_tags = new_tags(edits);
    const TagEdit* fresh = fresh_tags.comment;
    const TagInstance* tag = nullptr;
    for (const TagInstance& t : model.tags)
        if (t.type == TagType::VorbisComment) {
            tag = &t;
            break;
        }
    const auto is_comment = [](const FlacChainBlock& b) { return b.type == kVorbisComment; };
    const auto comment_block = std::find_if(blocks.begin(), blocks.end(), is_comment);
    const size_t comment = static_cast<size_t>(comment_block - blocks.begin());
    if ((comment < blocks.size()) != (tag != nullptr)) throw Failure(AG4_INTERNAL, "the Vorbis comment block and the comment tag of the model do not agree");

    plan.warnings = edits.warnings;   // P3: the resolver's messages come first
    plan.infos = edits.infos;
    if (!edits.per_tag() && !edits.has_batches()) {   // general fields alone that write nothing (none, or removals on a file without a comment): the field path copies the file
        for (const LayoutNode& n : regions) plan.steps.push_back(copy_step(n.range, kind_of(model, n)));
        warn_still_read(plan, model, src, edits.removed_fields, config);
        plan.mode = strategy != WriteStrategy::AlwaysRebuild && plan.in_place_capable() ? PlanMode::InPlace : PlanMode::Rebuild;
        return plan;
    }

    // a comment that only the resolver changes (ResolvedEdits::seam: the caller has no entry of it, so not a new comment of ag4_add_tag either) holds one batch
    // (no change per tag lies between its fields) and is built by the field path's entry point,
    // without the per-tag limits (P2, the seam); every other one by the replay of its changes
    const auto build = [&](const TagInstance* old, const TagEdit& e) {
        VorbisCommentBuilt built = edits.seam(e) ? build_vorbis_comment(old, src, std::get<ResolvedBatch>(e.changes.front()).edits)
                                                    : build_vorbis_comment_changes(old, src, e.changes, limits);
        plan.warnings.insert(plan.warnings.end(), built.warnings.begin(), built.warnings.end());
        plan.infos.insert(plan.infos.end(), built.infos.begin(), built.infos.end());
        return built;
    };

    std::vector<FlacRewrite> rewrites;
    std::optional<size_t> comment_window;   // the rewrite that holds the comment's block or its place (P13 (b), (c))
    const TagEdit* e = tag ? edits.find(tag->id) : nullptr;
    if (e && e->removed) {
        comment_window = rewrites.size();
        if (fresh) {   // P7: one window, at the old place; the new comment is the one read, so no second block takes over
            rewrites.push_back(comment_rewrite(comment, 1, build(nullptr, *fresh).body));
            fresh = nullptr;
        } else {
            rewrites.push_back(FlacRewrite{comment, 1, {}});
            const auto further = std::find_if(comment_block + 1, blocks.end(), is_comment);
            if (further != blocks.end()) plan.warnings.push_back("a second VORBIS_COMMENT block at offset " + std::to_string(further->range.offset) + " will be read as the comment");
        }
    } else if (tag && fresh) {
        throw Failure(AG4_INTERNAL, "a new Vorbis comment beside one that stays");
    } else if (e && !e->changes.empty()) {
        if (tag->damaged) throw Failure(AG4_UNSUPPORTED, "the Vorbis comment is damaged: it is not rewritten", static_cast<int64_t>(tag->range.offset));
        VorbisCommentBuilt built = build(tag, *e);
        if (built.unchanged && !edits.seam(*e)) plan.infos.push_back("the changes leave the fields of the Vorbis comment as they are: the block was copied");
        else {
            comment_window = rewrites.size();
            rewrites.push_back(comment_rewrite(comment, 1, std::move(built.body)));
        }
    }
    if (fresh) {
        comment_window = rewrites.size();
        rewrites.push_back(comment_rewrite(1, 0, build(nullptr, *fresh).body));
    }

    // the runs of PICTURE blocks of the file: removed as a whole (Q13), or changed per block (P12)
    std::optional<size_t> first_run_removed;   // the removal of the run that comes first in the chain (P13 (a))
    bool run_stays = false;
    for (const TagInstance& t : model.tags) {
        if (t.type != TagType::FlacPictures) continue;
        const TagEdit* pictures = edits.find(t.id);   // the resolver writes no picture (C2): the caller's entry
        if (pictures && pictures->removed) {
            if (!first_run_removed || t.range.offset < blocks[rewrites[*first_run_removed].first].range.offset) first_run_removed = rewrites.size();
            rewrites.push_back(picture_removal(chain, t));
            continue;
        }
        run_stays = true;
        if (!pictures) continue;
        RunChange change = run_change(chain, t, *pictures);
        if (!change.rewrite) continue;
        if (change.all_removed) plan.infos.push_back("the run of PICTURE blocks holds no block after the changes: it was removed");   // P12, Q5
        rewrites.push_back(std::move(*change.rewrite));
    }

    // a new run (P13): at the place of the first removed run when every run of the file goes (a), else behind the comment as the set leaves it (b), else
    // behind STREAMINFO (c); a run without a block is not written (N2)
    if (fresh_tags.pictures) {
        if (run_stays) throw Failure(AG4_INTERNAL, "a new run of PICTURE blocks beside a run that stays");   // the API refuses it (P13)
        std::vector<FlacContentBlock> run = new_run_blocks(*fresh_tags.pictures);
        if (run.empty()) {
            plan.infos.push_back("the new run of PICTURE blocks holds no block: it was not written");
        } else if (first_run_removed) {
            rewrites[*first_run_removed].blocks = std::move(run);
        } else if (comment_window) {
            std::vector<FlacContentBlock>& content = rewrites[*comment_window].blocks;
            content.insert(content.end(), std::make_move_iterator(run.begin()), std::make_move_iterator(run.end()));
        } else {
            rewrites.push_back(FlacRewrite{tag ? comment + 1 : 1, 0, std::move(run)});
        }
    }
    // chain order; an insertion in front of a block comes before the rewrite of that block
    std::sort(rewrites.begin(), rewrites.end(), [](const FlacRewrite& a, const FlacRewrite& b) { return a.first != b.first ? a.first < b.first : a.count < b.count; });

    FlacChainSteps laid_out = lay_out_flac(src, chain, rewrites, config);
    if (laid_out.steps.empty()) throw Failure(AG4_UNSUPPORTED, laid_out.why);   // InPlaceOnly, and a window without an in-place layout

    // the steps in file order; the layout nodes of the blocks are skipped, the blocks are laid out from the chain
    new_front_tag_steps(plan, src, edits, config);
    std::optional<std::vector<std::byte>> new_ape = new_ape_tag(plan, model, src, edits, config);
    const bool ape_comes = new_ape.has_value();
    const uint64_t ape_at = new_ape_offset(regions, plan.old_size);
    EdgeTagState state;
    for (const LayoutNode& n : regions) {
        if (new_ape && n.range.offset == ape_at) {
            plan.steps.push_back(emit_step({ape_at, 0}, RangeKind::Tag, std::move(*new_ape)));
            new_ape.reset();
        }
        if (n.name == "fLaC") {
            plan.steps.insert(plan.steps.end(), std::make_move_iterator(laid_out.steps.begin()), std::make_move_iterator(laid_out.steps.end()));
            continue;
        }
        if (n.range.offset >= chain.marker->range.end() && n.range.end() <= chain.end) continue;
        const RangeKind kind = kind_of(model, n);
        if (!edge_tag_steps(plan, model, src, n, edits, config, kind, state))   // the tags around the stream: only the rules write them for a general field
            plan.steps.push_back(copy_step(n.range, kind));
    }
    if (new_ape) plan.steps.push_back(emit_step({plan.old_size, 0}, RangeKind::Tag, std::move(*new_ape)));
    const bool id3v1_comes = new_id3v1_steps(plan, edits, config);
    finish_edge_tags(plan, state, id3v1_comes);
    if (ape_comes || id3v1_comes)   // concept chapter 1, rule 3; the measurements: tag-level-writing.md, "The caller decides: A2"
        plan.infos.push_back("other programs may take a tag behind a FLAC stream for damaged audio (flac refuses to decode such a file)");
    warn_still_read(plan, model, src, edits.removed_fields, config);
    if (!per_tag) {   // general fields alone (P8, owner decision 4 of 2026-11-14): no check B, and the field path's mode
        plan.mode = strategy != WriteStrategy::AlwaysRebuild && plan.in_place_capable() ? PlanMode::InPlace : PlanMode::Rebuild;
        return plan;
    }
    check_tags_at_end(plan, model, src, limits, chain.end);   // check B from the first frame (P8)

    plan.mode = strategy != WriteStrategy::AlwaysRebuild && plan.in_place_capable() && laid_out.in_place ? PlanMode::InPlace : PlanMode::Rebuild;   // P5: a window without its in-place layout is a rebuild
    if (strategy == WriteStrategy::InPlaceOnly && plan.mode != PlanMode::InPlace)
        throw Failure(AG4_UNSUPPORTED, "the changes cannot be written in place (WriteStrategy InPlaceOnly)");
    return plan;
}

}  // namespace ag4
