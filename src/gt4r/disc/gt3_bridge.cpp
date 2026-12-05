#include "gt4r/disc/gt3_bridge.h"

#include "base/config.h"
#include "base/log.h"
#include "formats/course/course_file.h"
#include "formats/course/road.h"
#include "formats/db/gt_db.h"
#include "formats/gs_memory.h"
#include "formats/menu/pmb.h"
#include "gt4r/formats/db/car_parts.h"
#include "gt4r/formats/db/specdb.h"
#include "menu/menu_scene.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>

namespace gt4r {

namespace {

std::string sanitize_label(const std::string& prefix, const std::string& gt3_label, const std::set<std::string>& used) {
    std::string base = prefix;
    for (char c : gt3_label) {
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_') base.push_back(c);
        else base.push_back('_');
    }
    if (base.size() > 40) base.resize(40);
    if (!used.count(base)) return base;
    for (int i = 2; i < 1000; ++i) {
        const std::string suffix = "_" + std::to_string(i);
        std::string cand = base.substr(0, 40 - suffix.size()) + suffix;
        if (!used.count(cand)) return cand;
    }
    return base;
}

// Folds common UTF-8 accented Latin characters (e.g. Citroën -> Citroen) and smart quotes
// into plain ASCII so maker matching and GT4's UI font handle them cleanly.
std::string fold_utf8_latin(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        const u8 c = u8(s[i]);
        if (c < 0x80) {
            out.push_back(char(c));
            ++i;
            continue;
        }
        // UTF-8 2-byte Latin-1 Supplement: C3 80..BF (U+00C0..U+00FF)
        if (c == 0xC3 && i + 1 < s.size()) {
            const u8 b = u8(s[i + 1]);
            char mapped = 0;
            if (b >= 0x80 && b <= 0x85) mapped = 'A';
            else if (b == 0x87) mapped = 'C';
            else if (b >= 0x88 && b <= 0x8B) mapped = 'E';
            else if (b >= 0x8C && b <= 0x8F) mapped = 'I';
            else if (b == 0x91) mapped = 'N';
            else if (b >= 0x92 && b <= 0x96) mapped = 'O';
            else if (b >= 0x99 && b <= 0x9C) mapped = 'U';
            else if (b == 0x9D) mapped = 'Y';
            else if (b >= 0xA0 && b <= 0xA5) mapped = 'a';
            else if (b == 0xA7) mapped = 'c';
            else if (b >= 0xA8 && b <= 0xAB) mapped = 'e';
            else if (b >= 0xAC && b <= 0xAF) mapped = 'i';
            else if (b == 0xB1) mapped = 'n';
            else if (b >= 0xB2 && b <= 0xB6) mapped = 'o';
            else if (b >= 0xB9 && b <= 0xBC) mapped = 'u';
            else if (b == 0xBD || b == 0xBF) mapped = 'y';
            if (mapped) {
                out.push_back(mapped);
                i += 2;
                continue;
            }
        }
        // UTF-8 3-byte smart quotes / dashes: E2 80 98..9D
        if (c == 0xE2 && i + 2 < s.size() && u8(s[i + 1]) == 0x80) {
            const u8 b = u8(s[i + 2]);
            if (b == 0x98 || b == 0x99) { out.push_back('\''); i += 3; continue; }
            if (b == 0x9C || b == 0x9D) { out.push_back('"'); i += 3; continue; }
            if (b == 0x93 || b == 0x94) { out.push_back('-'); i += 3; continue; }
        }
        // Skip other multi-byte sequences cleanly
        if ((c & 0xE0) == 0xC0) i += 2;
        else if ((c & 0xF0) == 0xE0) i += 3;
        else if ((c & 0xF8) == 0xF0) i += 4;
        else ++i;
    }
    return out;
}

std::string normalize_maker_key(std::string_view s) {
    const std::string folded = gt3r::to_lower(fold_utf8_latin(s));
    std::string out;
    out.reserve(folded.size());
    for (char c : folded)
        if (c != ' ' && c != '-' && c != '_' && c != '.') out.push_back(c);
    return out;
}

std::string match_maker(const std::string& gt3_maker, const std::map<std::string, std::string>& gt4_makers) {
    if (gt3_maker.empty()) return {};
    const std::string key = normalize_maker_key(gt3_maker);
    if (const auto it = gt4_makers.find(key); it != gt4_makers.end()) return it->second;

    static const std::pair<const char*, const char*> kAliases[] = {
        {"mercedesbenz", "mercedes"},
        {"vw", "volkswagen"},
        {"mine's", "mines"},
        {"tom's", "toms"},
        {"gm", "chevrolet"},
        {"tickford", "fpv"},
    };
    for (const auto& [k, v] : kAliases)
        if (key == k)
            if (const auto it = gt4_makers.find(v); it != gt4_makers.end()) return it->second;

    return {};
}

std::optional<db::ModCarDef::TireSize> read_gt3_tire_size(const gt3r::data::CarDatabase& db, const std::string& size_label) {
    if (size_label.empty()) return std::nullopt;
    const ByteSpan* sz = db.record(gt3r::data::TableId::TireSize, size_label);
    if (!sz || sz->size() < 0x0B) return std::nullopt;
    const u8 rim = (*sz)[0x08];
    const u8 aspect_5 = (*sz)[0x09];
    const u8 width_5 = (*sz)[0x0A];
    if (width_5 == 0 || aspect_5 == 0 || rim == 0) return std::nullopt;
    db::ModCarDef::TireSize out;
    out.width_5 = width_5;
    out.aspect_5 = aspect_5;
    out.rim_10 = u8(std::min<u32>(255, u32(rim) * 10u));
    return out;
}

std::string classify_gt3_course(std::string_view base_label, u8 surface) {
    if (surface == 2) return "DirtAndSnowList";
    if (base_label == "akasaka" || base_label == "seattle" || base_label == "rome" || base_label == "ssr5" ||
        base_label == "ssr5_wet" || base_label == "route5" || base_label == "route5_dry" || base_label == "route5_wet" ||
        base_label == "ssr11" || base_label == "route11" || base_label == "route11_dry" || base_label == "clubman" ||
        base_label == "tokyo")
        return "CityCourseList";
    if (base_label == "laguna" || base_label == "monaco" || base_label == "cote_d_azur")
        return "RealCircuitList";
    return "RoadTrackList";
}

} // namespace

std::vector<BridgedCourseDef> Gt3Bridge::build_courses(db::SpecDb& gt4_db) {
    std::lock_guard lock(mutex_);
    std::vector<BridgedCourseDef> defs;
    for (Slot& s : slots_) s.course_sources.clear();

    bool any = false;
    for (const Slot& s : slots_)
        if (s.vfs && s.enabled) any = true;
    if (!any) return defs;

    std::set<std::string> used_labels;
    for (const db::CourseEntry& c : gt4_db.courses()) {
        if (c.label.rfind("gt3_", 0) == 0 || c.label.rfind("gtc_", 0) == 0) continue;
        used_labels.insert(c.label);
    }
    std::set<std::string> seen_source_labels;

    for (Slot& s : slots_) {
        if (!s.vfs || !s.enabled) continue;
        size_t skipped_license = 0, skipped_missing = 0, skipped_dup = 0;
        std::map<std::string, size_t> forward_idx;
        std::vector<std::pair<std::string, std::string>> reverses;

        for (const gt3r::data::Course& c : s.db.courses()) {
            if (c.label.empty() || c.label.rfind("L_", 0) == 0) {
                ++skipped_license;
                continue;
            }
            if (!allow_duplicates_ && (used_labels.count(c.label) || !seen_source_labels.insert(c.label).second)) {
                ++skipped_dup;
                continue;
            }
            const std::string path = gt3r::course_file_path(*s.vfs, c.label);
            if (path.empty()) {
                ++skipped_missing;
                continue;
            }
            const bool is_rev = c.label.rfind("r_", 0) == 0;
            const std::string base = is_rev ? c.label.substr(2) : c.label;
            const std::string gt4_label = is_rev
                ? sanitize_label("r_" + s.label_prefix, base, used_labels)
                : sanitize_label(s.label_prefix, base, used_labels);
            used_labels.insert(gt4_label);

            BridgedCourseDef def;
            def.label = gt4_label;
            def.base_label = base;
            def.name = fold_utf8_latin(c.name);
            if (def.name.empty()) def.name = c.label;
            def.category = classify_gt3_course(base, c.surface);
            def.surface = c.surface;
            def.is_reverse = is_rev;
            if (const std::optional<Bytes> raw_crs = s.vfs->read(path)) {
                try {
                    const gt3r::course::CourseFile cf = gt3r::course::CourseFile::parse(*raw_crs);
                    const ByteSpan gtrw = cf.section(*raw_crs, gt3r::course::kSlotRoad);
                    if (gtrw.size() >= 4 && gtrw[0] == 'G' && gtrw[1] == 'T' && gtrw[2] == 'R' &&
                        gtrw[3] == 'W') {
                        const gt3r::course::Road rd = gt3r::course::Road::parse(gtrw);
                        def.length_m = rd.length;
                        float min_y = 1e30f, max_y = -1e30f;
                        for (const auto& seg : rd.segments)
                            for (const auto& v : seg.vertices)
                                min_y = std::min(min_y, v.y), max_y = std::max(max_y, v.y);
                        if (max_y > min_y) def.height_m = max_y - min_y;
                    }
                } catch (const std::exception&) {
                }
            }

            s.course_sources[gt4_label] = Gt3CourseSource{c.label, base, path, c.surface, is_rev};
            if (!is_rev) forward_idx[base] = defs.size();
            else reverses.emplace_back(base, gt4_label);
            defs.push_back(std::move(def));
        }

        for (const auto& [base, rev_label] : reverses) {
            if (const auto it = forward_idx.find(base); it != forward_idx.end())
                defs[it->second].reverse_label = rev_label;
        }
        LOG_INFO("Disc bridge [%s]: %zu courses (skipped %zu license + %zu missing + %zu duplicate)",
                 s.id.c_str(), s.course_sources.size(), skipped_license, skipped_missing, skipped_dup);
    }

    return defs;
}

std::string Gt3Bridge::open_slot(size_t slot, const std::string& path) {
    if (slot >= kSlotCount) return "Invalid bridge slot.";
    if (path.empty()) return "No disc image path.";

    std::unique_ptr<gt3r::Disc> disc;
    try {
        disc = gt3r::Disc::open(path);
    } catch (const std::exception& e) {
        return e.what();
    }
    auto vfs = std::make_shared<gt3r::Vfs>(&disc->volume());
    gt3r::data::CarDatabase db;
    if (!db.load(*vfs)) {
        const std::string err = db.player_error();
        return err.empty() ? "Could not read car database." : err;
    }
    gt3r::race::CarColors colors;
    colors.load(*vfs);

    std::map<u32, std::string> color_names;
    if (const auto c = vfs->read("database/carcolor.db")) {
        if (const auto sdb = vfs->read("database/carcolor.sdb")) {
            try {
                const gt3r::db::StringTable names = gt3r::db::StringTable::parse(*sdb);
                const ByteSpan d(*c);
                if (d.size() >= 0x14) {
                    const u32 defs = gt3r::rd32(d, 0x10);
                    if (defs + 4 <= d.size()) {
                        const u32 n = gt3r::rd32(d, defs);
                        auto name_at = [&](size_t o) {
                            std::string nm = names.at(gt3r::rd32(d, o));
                            while (!nm.empty() && nm.back() == '\0') nm.pop_back();
                            return fold_utf8_latin(nm);
                        };
                        for (u32 i = 0; i < n && defs + 4 + 16 * size_t(i + 1) <= d.size(); ++i) {
                            const size_t o = defs + 4 + 16 * size_t(i);
                            std::string nm = name_at(o + 4);
                            if (nm.empty()) nm = name_at(o + 8);
                            if (!nm.empty()) color_names.emplace(gt3r::rd32(d, o), std::move(nm));
                        }
                    }
                }
            } catch (const std::exception& e) {
                LOG_WARN("Disc bridge [%s]: carcolor.sdb: %s", slots_[slot].id.c_str(), e.what());
            }
        }
    }

    std::lock_guard lock(mutex_);
    Slot& s = slots_[slot];
    s.disc = std::move(disc);
    s.vfs = std::move(vfs);
    s.db = std::move(db);
    s.colors = std::move(colors);
    s.color_names = std::move(color_names);
    s.path = path;
    s.sources.clear();
    s.course_sources.clear();
    s.pictures_scanned = false;
    s.thumbs.clear();
    s.logos.clear();
    s.course_thumbs.clear();
    s.course_logos.clear();
    s.course_maps.clear();
    s.atlas_cache.clear();
    s.stills_loaded = false;
    s.course_previews = {};
    return {};
}

void Gt3Bridge::close_slot(size_t slot) {
    if (slot >= kSlotCount) return;
    std::lock_guard lock(mutex_);
    Slot& s = slots_[slot];
    s.disc.reset();
    s.vfs.reset();
    s.db = {};
    s.colors = {};
    s.color_names.clear();
    s.path.clear();
    s.sources.clear();
    s.course_sources.clear();
    s.pictures_scanned = false;
    s.thumbs.clear();
    s.logos.clear();
    s.course_thumbs.clear();
    s.course_logos.clear();
    s.course_maps.clear();
    s.atlas_cache.clear();
    s.stills_loaded = false;
    s.course_previews = {};
}

bool Gt3Bridge::has_slot(size_t slot) const {
    if (slot >= kSlotCount) return false;
    std::lock_guard lock(mutex_);
    return slots_[slot].vfs != nullptr;
}

bool Gt3Bridge::slot_enabled(size_t slot) const {
    if (slot >= kSlotCount) return false;
    std::lock_guard lock(mutex_);
    return slots_[slot].enabled;
}

void Gt3Bridge::set_slot_enabled(size_t slot, bool on) {
    if (slot >= kSlotCount) return;
    std::lock_guard lock(mutex_);
    slots_[slot].enabled = on;
}

bool Gt3Bridge::any_enabled() const {
    std::lock_guard lock(mutex_);
    for (const Slot& s : slots_)
        if (s.vfs && s.enabled) return true;
    return false;
}

bool Gt3Bridge::allow_duplicates() const {
    std::lock_guard lock(mutex_);
    return allow_duplicates_;
}

void Gt3Bridge::set_allow_duplicates(bool on) {
    std::lock_guard lock(mutex_);
    allow_duplicates_ = on;
}

const std::string& Gt3Bridge::slot_path(size_t slot) const {
    static const std::string kEmpty;
    if (slot >= kSlotCount) return kEmpty;
    std::lock_guard lock(mutex_);
    return slots_[slot].path;
}

const gt3r::DiscInfo* Gt3Bridge::slot_info(size_t slot) const {
    if (slot >= kSlotCount) return nullptr;
    std::lock_guard lock(mutex_);
    return slots_[slot].disc ? &slots_[slot].disc->info() : nullptr;
}

size_t Gt3Bridge::slot_car_count(size_t slot) const {
    if (slot >= kSlotCount) return 0;
    std::lock_guard lock(mutex_);
    return slots_[slot].sources.size();
}

std::vector<gt3r::Vfs*> Gt3Bridge::fallback_vfs_list() const {
    std::lock_guard lock(mutex_);
    std::vector<gt3r::Vfs*> out;
    for (const Slot& s : slots_)
        if (s.vfs && s.enabled) out.push_back(s.vfs.get());
    return out;
}

std::vector<db::ModCarDef> Gt3Bridge::build_mod_cars(db::SpecDb& gt4_db, const std::map<int, std::string>& makers) {
    std::lock_guard lock(mutex_);
    std::vector<db::ModCarDef> defs;
    for (Slot& s : slots_) s.sources.clear();

    bool any = false;
    for (const Slot& s : slots_)
        if (s.vfs && s.enabled) any = true;
    if (!any) return defs;

    // Find a valid GT4 donor per drivetrain (0 FR, 1 FF, 2 4WD, 3 MR, 4 RR).
    std::string donors[5];
    std::string fallback_donor;
    const db::Table* dt_table = gt4_db.table("DRIVETRAIN");
    for (const db::CarEntry& c : gt4_db.cars()) {
        if (c.label.rfind("gt3_", 0) == 0 || c.label.rfind("gtc_", 0) == 0 || gt4_db.mod_cars().def(c.label)) continue;
        if (!gt4_db.car_file(u64(c.id))) continue;
        if (fallback_donor.empty()) fallback_donor = c.label;
        if (dt_table) {
            if (const std::optional<u32> dt_id = gt4_db.default_part(c.label, u32(db::PartTable::Drivetrain))) {
                const ByteSpan r = dt_table->row(*dt_id);
                if (r.size() > 0x10 && r[0x10] < 5 && donors[r[0x10]].empty()) donors[r[0x10]] = c.label;
            }
        }
        bool all = !fallback_donor.empty();
        for (const auto& d : donors)
            if (d.empty()) all = false;
        if (all) break;
    }
    if (fallback_donor.empty()) {
        LOG_WARN("Disc bridge: no GT4 donor car found (gt4 cars: %zu)", gt4_db.cars().size());
        return defs;
    }

    std::map<std::string, std::string> gt4_makers;
    for (const auto& [_, name] : gt4_db.tuners()) gt4_makers[normalize_maker_key(name)] = name;
    for (const auto& [_, name] : makers) gt4_makers[normalize_maker_key(name)] = name;
    const std::string polyphony = match_maker("polyphony", gt4_makers);

    std::set<std::string> used_labels;
    for (const db::CarEntry& c : gt4_db.cars()) used_labels.insert(c.label);
    std::set<std::string> seen_source_labels;

    for (Slot& s : slots_) {
        if (!s.vfs || !s.enabled) continue;
        LOG_INFO("Disc bridge [%s]: scanning %zu cars (donor=%s, fallback_brand=%s)", s.id.c_str(), s.db.cars().size(),
                 fallback_donor.c_str(), polyphony.empty() ? "donor" : polyphony.c_str());

        size_t skipped_parts = 0, skipped_model = 0, skipped_dup = 0;
        for (const gt3r::data::Car& c : s.db.cars()) {
            if (!allow_duplicates_ && (used_labels.count(c.label) || !seen_source_labels.insert(c.label).second)) {
                ++skipped_dup;
                continue;
            }
            const auto body = s.db.body(c.parts[5]);
            const auto chassis = s.db.chassis(c.parts[3]);
            const auto engine = s.db.engine(c.parts[6]);
            const auto dt = s.db.drivetrain(c.parts[13]);
            const auto gear = s.db.gearbox(c.parts[18]);
            if (!body || !chassis || !engine || !dt || !gear || body->model.empty()) {
                ++skipped_parts;
                continue;
            }

            // Verify the car's model actually exists on this bridged disc.
            const std::string day_path = "cars/day/" + body->model;
            const std::string menu_path = "menu/cars/" + body->model;
            if (!s.vfs->exists(day_path) && !s.vfs->exists(menu_path)) {
                ++skipped_model;
                continue;
            }

            const std::string gt4_label = sanitize_label(s.label_prefix, c.label, used_labels);
            used_labels.insert(gt4_label);

            db::ModCarDef d;
            d.label = gt4_label;
            d.file = "gt3://" + s.id + "/" + c.label;
            d.mod = s.id;
            d.name = fold_utf8_latin(!c.latin_name.empty() ? c.latin_name : c.name);
            if (d.name.empty()) d.name = c.label;
            d.maker = match_maker(c.maker, gt4_makers);
            if (d.maker.empty()) d.maker = polyphony;
            const u8 drive = dt->drive_type < 5 ? dt->drive_type : 0;
            d.donor = !donors[drive].empty() ? donors[drive] : fallback_donor;
            d.gt3_model = body->model;
            if (c.year > 0) d.year = c.year;
            d.price = (s.db.language() == gt3r::Language::JP) ? c.price * 100u : c.price;
            d.for_sale = true;

            if (chassis->weight_kg > 0) {
                const double scale = body->weight_permille > 0 ? double(body->weight_permille) / 1000.0 : 1.0;
                d.weight_kg = u16(std::clamp(std::lround(chassis->weight_kg * scale), 100L, 65000L));
            }
            if (chassis->length_mm > 0) d.length_mm = chassis->length_mm;
            if (body->width_mm > 0) d.width_mm = body->width_mm;
            if (chassis->height_mm > 0) d.height_mm = chassis->height_mm;
            if (chassis->wheelbase_mm > 0) d.wheelbase_mm = chassis->wheelbase_mm;
            if (body->front_tread_mm > 0) d.front_track_mm = body->front_tread_mm;
            if (body->rear_tread_mm > 0) d.rear_track_mm = body->rear_tread_mm;
            if (chassis->front_weight_pct > 0 && chassis->front_weight_pct < 100) d.front_weight_pct = chassis->front_weight_pct;
            if (const ByteSpan* su = s.db.record(gt3r::data::TableId::Suspension, c.parts[19]); su && su->size() >= 0x56) {
                const u16 rh = u16((*su)[0x54]) | (u16((*su)[0x55]) << 8);
                if (rh > 0 && rh < 1000) d.ride_height_mm = rh;
            }

            d.drive = drive;
            if (drive == 2 && dt->front_torque[2] > 0 && dt->front_torque[2] <= 100) d.front_torque_pct = dt->front_torque[2];

            const size_t n_gears = std::min<size_t>(gear->gears, gear->ratios.size());
            for (size_t i = 0; i < n_gears; ++i)
                if (gear->ratios[i] > 0.05f) d.gears.push_back(gear->ratios[i]);
            if (gear->final_drive > 0.05f) d.final_drive = gear->final_drive;
            if (gear->reverse > 0.05f) d.reverse = gear->reverse;

            const float scale = engine->torque_scale_pct ? float(engine->torque_scale_pct) / 100.0f : 1.0f;
            const size_t n_pts = std::min(engine->rpm.size(), engine->torque.size());
            for (size_t i = 0; i < n_pts; ++i) {
                if (engine->rpm[i] > 0 && engine->torque[i] > 0)
                    d.curve.push_back({float(engine->rpm[i]), engine->torque[i] * scale * 9.80665f});
            }
            if (engine->rpm_limit_x100 > 0) d.max_rpm = float(engine->rpm_limit_x100) * 100.0f;
            if (engine->power_ps > 0) d.power_kw = float(engine->power_ps) * 0.73549875f;
            if (engine->torque_kgfm > 0) d.torque_nm = engine->torque_kgfm * 9.80665f;
            if (engine->sound_id > 0) d.sound_id = engine->sound_id;

            if (const auto ft = s.db.tire(gt3r::data::TableId::FrontTire, c.parts[22]))
                d.front_tire = read_gt3_tire_size(s.db, ft->size);
            if (const auto rt = s.db.tire(gt3r::data::TableId::RearTire, c.parts[23]))
                d.rear_tire = read_gt3_tire_size(s.db, rt->size);

            if (const std::vector<u32>* pids = s.colors.ids(body->model)) {
                const size_t count = std::min<size_t>(pids->size(), 64);
                for (size_t i = 0; i < count; ++i) {
                    const u32 pid = (*pids)[i];
                    const u32 rgb = s.colors.rgb(pid);
                    const auto nit = s.color_names.find(pid);
                    const std::string cname = nit != s.color_names.end() ? nit->second : std::string();
                    d.paints.push_back({cname, {u8(rgb & 0xFFu), u8((rgb >> 8) & 0xFFu), u8((rgb >> 16) & 0xFFu)}});
                }
            }
            if (d.paints.empty()) d.paints.push_back({"", {200, 200, 200}});

            const gt3r::data::CarDatabase::EngineSound es = s.db.engine_sound(c);
            s.sources[gt4_label] = Gt3CarSource{c.label, body->model, engine->sound_id, es.variant};
            defs.push_back(std::move(d));
        }

        if (skipped_parts || skipped_model || skipped_dup)
            LOG_INFO("Disc bridge [%s]: skipped %zu (missing parts) + %zu (missing model) + %zu (duplicate)", s.id.c_str(),
                     skipped_parts, skipped_model, skipped_dup);
    }

    return defs;
}

const Gt3Bridge::Slot* Gt3Bridge::find_slot_for_car_locked(const std::string& gt4_label, const Gt3CarSource** out_src) const {
    for (const Slot& s : slots_) {
        if (!s.vfs || !s.enabled) continue;
        if (const auto it = s.sources.find(gt4_label); it != s.sources.end()) {
            if (out_src) *out_src = &it->second;
            return &s;
        }
    }
    return nullptr;
}

const Gt3CarSource* Gt3Bridge::find(const std::string& gt4_label) const {
    std::lock_guard lock(mutex_);
    const Gt3CarSource* src = nullptr;
    find_slot_for_car_locked(gt4_label, &src);
    return src;
}

std::optional<Bytes> Gt3Bridge::read_car_model(const std::string& gt4_label, bool menu, bool night) const {
    std::lock_guard lock(mutex_);
    const Gt3CarSource* src = nullptr;
    const Slot* s = find_slot_for_car_locked(gt4_label, &src);
    if (!s || !src) return std::nullopt;
    if (menu) {
        if (std::optional<Bytes> b = s->vfs->read("menu/cars/" + src->gt3_model)) return b;
        return s->vfs->read("cars/day/" + src->gt3_model);
    }
    if (night) {
        if (std::optional<Bytes> b = s->vfs->read("cars/night/" + src->gt3_model)) return b;
    }
    return s->vfs->read("cars/day/" + src->gt3_model);
}

std::optional<Bytes> Gt3Bridge::read_brake_parts() const {
    std::lock_guard lock(mutex_);
    for (const Slot& s : slots_) {
        if (!s.vfs || !s.enabled) continue;
        if (std::optional<Bytes> b = s.vfs->read("race/brake.bin")) return b;
    }
    return std::nullopt;
}

std::optional<Bytes> Gt3Bridge::read_disc_file_for_course(const std::string& gt4_course_label, const std::string& vfs_path) const {
    std::lock_guard lock(mutex_);
    for (const Slot& s : slots_) {
        if (!s.vfs || !s.enabled) continue;
        if (s.course_sources.count(gt4_course_label)) {
            if (std::optional<Bytes> b = s.vfs->read(vfs_path)) return b;
        }
    }
    for (const Slot& s : slots_) {
        if (!s.vfs || !s.enabled) continue;
        if (std::optional<Bytes> b = s.vfs->read(vfs_path)) return b;
    }
    return std::nullopt;
}

void Gt3Bridge::init_pictures_locked(const Slot& s) const {
    if (s.pictures_scanned || !s.vfs || !s.disc) return;
    s.pictures_scanned = true;

    std::set<std::string> gt3_labels;
    for (const auto& [_, src] : s.sources) gt3_labels.insert(src.gt3_label);
    std::set<std::string> gt3_course_labels;
    for (const auto& [_, csrc] : s.course_sources) {
        gt3_course_labels.insert(csrc.gt3_label);
        gt3_course_labels.insert(csrc.base_label);
    }

    std::string lang = "US";
    if (s.disc->info().region == gt3r::Region::Japan) lang = "JP";
    else if (s.disc->info().region == gt3r::Region::Europe) lang = "UK";

    std::vector<std::string> files = gt3r::menu::list_menu_files(*s.vfs, lang, ".pmb");
    if (files.empty() && lang != "US") files = gt3r::menu::list_menu_files(*s.vfs, "US", ".pmb");

    auto strip_suffix = [](const std::string& str, const char* suffix) -> std::optional<std::string> {
        const size_t n = std::strlen(suffix);
        if (str.size() > n && str.compare(str.size() - n, n, suffix) == 0) return str.substr(0, str.size() - n);
        return std::nullopt;
    };
    auto match_car_label = [&](const std::string& name) -> std::string {
        if (gt3_labels.count(name)) return name;
        if (name.rfind("ar_", 0) == 0 && gt3_labels.count(name.substr(3))) return name.substr(3);
        if (name.rfind("arm_", 0) == 0 && gt3_labels.count(name.substr(4))) return name.substr(4);
        if (name.rfind("gtc", 0) == 0) {
            if (const size_t u = name.find('_'); u != std::string::npos && gt3_labels.count(name.substr(u + 1)))
                return name.substr(u + 1);
        }
        return {};
    };

    for (const std::string& pmb_path : files) {
        const bool is_arcade = pmb_path.find("/arcade") != std::string::npos;
        const bool is_gtmode = pmb_path.find("/gt_mode") != std::string::npos;
        const bool is_concept = pmb_path.find("/concept") != std::string::npos;
        if (!is_arcade && !is_gtmode && !is_concept) continue;

        const std::optional<Bytes> raw = s.vfs->read(pmb_path);
        if (!raw || !gt3r::menu::PmbFile::is_pmb(*raw)) continue;
        gt3r::menu::PmbFile pmb;
        try {
            pmb = gt3r::menu::PmbFile::parse(*raw);
        } catch (const std::exception&) {
            continue;
        }

        std::function<void(const gt3r::menu::Element&)> visit_elem = [&](const gt3r::menu::Element& e) {
            for (const gt3r::menu::Element& a : e.alt) visit_elem(a);
            if (!e.image) return;
            const PmbSprite sp{pmb_path, e.image->image, e.image->uv, e.w, e.h};
            if (const std::optional<std::string> mini_base = strip_suffix(e.name, "_mini")) {
                const std::string car_label = match_car_label(*mini_base);
                if (!car_label.empty()) s.thumbs.try_emplace(car_label, sp);
                else if (gt3_course_labels.count(*mini_base)) s.course_thumbs.try_emplace(*mini_base, sp);
                return;
            }
            if (const std::optional<std::string> logo_base = strip_suffix(e.name, "_logo")) {
                if (gt3_course_labels.count(*logo_base)) {
                    s.course_logos.try_emplace(*logo_base, sp);
                    return;
                }
            }
            if (gt3_course_labels.count(e.name)) {
                s.course_maps.try_emplace(e.name, sp);
            }
            const std::string label = match_car_label(e.name);
            if (label.empty()) return;
            if (is_arcade || is_concept) {
                if (e.w > 0 && e.w <= 140.0f && e.h > 0 && e.h <= 90.0f) s.thumbs.try_emplace(label, sp);
                else if (e.w > 140.0f || e.h > 90.0f) s.logos.try_emplace(label, sp);
            } else if (is_gtmode) {
                s.logos.try_emplace(label, sp);
            }
        };

        for (const gt3r::menu::Page& page : pmb.pages) {
            for (const gt3r::menu::Element& e : page.items) visit_elem(e);
            for (const gt3r::menu::Layer& layer : page.layers) {
                for (const gt3r::menu::Element& e : layer.elements) visit_elem(e);
                for (const gt3r::menu::Element& e : layer.widgets) visit_elem(e);
            }
        }
    }
    LOG_INFO("Disc bridge [%s]: indexed %zu thumbnails and %zu logos from .pmb atlases", s.id.c_str(), s.thumbs.size(), s.logos.size());
}

std::optional<gt3r::Tex1::Image> Gt3Bridge::crop_sprite_locked(const Slot& s, const PmbSprite& sp) const {
    const auto key = std::make_pair(sp.pmb_path, sp.image_index);
    auto it = s.atlas_cache.find(key);
    if (it == s.atlas_cache.end()) {
        const std::optional<Bytes> raw = s.vfs->read(sp.pmb_path);
        if (!raw) return std::nullopt;
        gt3r::Tex1::Image decoded;
        try {
            const gt3r::menu::PmbFile pmb = gt3r::menu::PmbFile::parse(*raw);
            if (sp.image_index >= pmb.images.size()) return std::nullopt;
            const Bytes tex_bytes = pmb.image_data(*raw, sp.image_index);
            if (!gt3r::Tex1::is_tex1(tex_bytes)) return std::nullopt;
            const gt3r::Tex1 tex = gt3r::Tex1::parse(tex_bytes);
            if (tex.textures.empty()) return std::nullopt;
            gt3r::GsMemory gs;
            tex.upload(tex_bytes, gs);
            decoded = tex.decode(gs, 0);
        } catch (const std::exception&) {
            return std::nullopt;
        }
        if (!decoded.width || !decoded.height || decoded.rgba.empty()) return std::nullopt;
        it = s.atlas_cache.emplace(key, std::move(decoded)).first;
    }

    const gt3r::Tex1::Image& src = it->second;
    float u0 = sp.uv[0], u1 = sp.uv[0], v0 = sp.uv[1], v1 = sp.uv[1];
    for (int i = 1; i < 4; ++i) {
        u0 = std::min(u0, sp.uv[i * 2]);
        u1 = std::max(u1, sp.uv[i * 2]);
        v0 = std::min(v0, sp.uv[i * 2 + 1]);
        v1 = std::max(v1, sp.uv[i * 2 + 1]);
    }
    const u32 x0 = u32(std::clamp<long>(std::lround(u0 * src.width), 0, long(src.width)));
    const u32 x1 = u32(std::clamp<long>(std::lround(u1 * src.width), 0, long(src.width)));
    const u32 y0 = u32(std::clamp<long>(std::lround(v0 * src.height), 0, long(src.height)));
    const u32 y1 = u32(std::clamp<long>(std::lround(v1 * src.height), 0, long(src.height)));
    if (x1 <= x0 || y1 <= y0) return std::nullopt;

    gt3r::Tex1::Image out;
    out.width = x1 - x0;
    out.height = y1 - y0;
    out.rgba.resize(size_t(out.width) * out.height);
    for (u32 y = 0; y < out.height; ++y)
        for (u32 x = 0; x < out.width; ++x) {
            const u32 px = src.rgba[size_t(y0 + y) * src.width + (x0 + x)];
            const u32 a = std::min<u32>(255u, ((px >> 24) * 255u + 64u) / 128u);
            out.rgba[size_t(y) * out.width + x] = (px & 0x00FFFFFFu) | (a << 24);
        }
    return out;
}

std::optional<std::pair<float, float>> Gt3Bridge::car_picture_size(const std::string& gt4_label, bool logo) const {
    std::lock_guard lock(mutex_);
    const Gt3CarSource* src = nullptr;
    const Slot* s = find_slot_for_car_locked(gt4_label, &src);
    if (!s || !src) return std::nullopt;
    init_pictures_locked(*s);
    const auto& map = logo ? s->logos : s->thumbs;
    const auto it = map.find(src->gt3_label);
    if (it == map.end() || it->second.w <= 0 || it->second.h <= 0) return std::nullopt;
    return std::pair{it->second.w, it->second.h};
}

std::optional<gt3r::Tex1::Image> Gt3Bridge::read_car_picture(const std::string& gt4_label, bool logo) const {
    std::lock_guard lock(mutex_);
    const Gt3CarSource* src = nullptr;
    const Slot* s = find_slot_for_car_locked(gt4_label, &src);
    if (!s || !src) return std::nullopt;
    init_pictures_locked(*s);
    const auto& map = logo ? s->logos : s->thumbs;
    const auto it = map.find(src->gt3_label);
    if (it == map.end()) return std::nullopt;
    return crop_sprite_locked(*s, it->second);
}

const Gt3Bridge::Slot* Gt3Bridge::find_slot_for_course_locked(const std::string& gt4_label, const Gt3CourseSource** out_src) const {
    for (const Slot& s : slots_) {
        if (!s.vfs || !s.enabled) continue;
        if (const auto it = s.course_sources.find(gt4_label); it != s.course_sources.end()) {
            if (out_src) *out_src = &it->second;
            return &s;
        }
    }
    return nullptr;
}

const Gt3CourseSource* Gt3Bridge::find_course(const std::string& gt4_label) const {
    std::lock_guard lock(mutex_);
    const Gt3CourseSource* src = nullptr;
    find_slot_for_course_locked(gt4_label, &src);
    return src;
}

std::optional<Bytes> Gt3Bridge::read_course_file(const std::string& gt4_label) const {
    std::lock_guard lock(mutex_);
    const Gt3CourseSource* src = nullptr;
    const Slot* s = find_slot_for_course_locked(gt4_label, &src);
    if (!s || !src) return std::nullopt;
    return s->vfs->read(src->gt3_path);
}

std::optional<std::pair<gt3r::Vfs*, std::string>> Gt3Bridge::find_course_movie_vfs(const std::string& gt4_label) const {
    std::lock_guard lock(mutex_);
    const Gt3CourseSource* src = nullptr;
    const Slot* s = find_slot_for_course_locked(gt4_label, &src);
    if (!s || !src) return std::nullopt;
    const std::string p1 = "stream/" + src->gt3_label + "_full.pss";
    if (s->vfs->exists(p1)) return std::pair{s->vfs.get(), p1};
    if (src->reverse) {
        const std::string p2 = "stream/" + src->base_label + "_full.pss";
        if (s->vfs->exists(p2)) return std::pair{s->vfs.get(), p2};
    }
    return std::nullopt;
}

std::optional<Bytes> Gt3Bridge::read_course_movie(const std::string& gt4_label) const {
    std::lock_guard lock(mutex_);
    const Gt3CourseSource* src = nullptr;
    const Slot* s = find_slot_for_course_locked(gt4_label, &src);
    if (!s || !src) return std::nullopt;
    if (std::optional<Bytes> b = s->vfs->read("stream/" + src->gt3_label + "_full.pss")) return b;
    if (src->reverse) {
        if (std::optional<Bytes> b = s->vfs->read("stream/" + src->base_label + "_full.pss")) return b;
    }
    return std::nullopt;
}

std::optional<gt3r::video::RgbaImage> Gt3Bridge::read_course_still(const std::string& gt4_label) const {
    std::lock_guard lock(mutex_);
    const Gt3CourseSource* src = nullptr;
    const Slot* s = find_slot_for_course_locked(gt4_label, &src);
    if (!s || !src) return std::nullopt;
    if (!s->stills_loaded) {
        s->stills_loaded = true;
        s->course_previews.load(*s->vfs);
    }
    if (const auto* img = s->course_previews.image(src->gt3_label, true)) return *img;
    if (src->reverse) {
        if (const auto* img = s->course_previews.image(src->base_label, true)) return *img;
    }
    return std::nullopt;
}

std::optional<std::pair<float, float>> Gt3Bridge::course_picture_size(const std::string& gt4_label, int kind) const {
    std::lock_guard lock(mutex_);
    const Gt3CourseSource* src = nullptr;
    const Slot* s = find_slot_for_course_locked(gt4_label, &src);
    if (!s || !src) return std::nullopt;
    if (kind == 0) {
        if (!s->stills_loaded) {
            s->stills_loaded = true;
            s->course_previews.load(*s->vfs);
        }
        const gt3r::video::RgbaImage* img = s->course_previews.image(src->gt3_label, true);
        if (!img && src->reverse) img = s->course_previews.image(src->base_label, true);
        if (img && img->width > 0 && img->height > 0) return std::pair{float(img->width), float(img->height)};
    }
    init_pictures_locked(*s);
    const auto& map = kind == 0 ? s->course_thumbs : kind == 1 ? s->course_logos : s->course_maps;
    auto it = map.find(src->gt3_label);
    if (it == map.end() && src->reverse) it = map.find(src->base_label);
    if (it == map.end() || it->second.w <= 0 || it->second.h <= 0) return std::nullopt;
    return std::pair{it->second.w, it->second.h};
}

std::optional<gt3r::Tex1::Image> Gt3Bridge::read_course_picture(const std::string& gt4_label, int kind) const {
    std::lock_guard lock(mutex_);
    const Gt3CourseSource* src = nullptr;
    const Slot* s = find_slot_for_course_locked(gt4_label, &src);
    if (!s || !src) return std::nullopt;
    if (kind == 0) {
        if (!s->stills_loaded) {
            s->stills_loaded = true;
            s->course_previews.load(*s->vfs);
        }
        const gt3r::video::RgbaImage* img = s->course_previews.image(src->gt3_label, true);
        if (!img && src->reverse) img = s->course_previews.image(src->base_label, true);
        if (img && img->width > 0 && img->height > 0 && !img->rgba.empty()) {
            gt3r::Tex1::Image out;
            out.width = img->width;
            out.height = img->height;
            out.rgba = img->rgba;
            return out;
        }
    }
    init_pictures_locked(*s);
    const auto& map = kind == 0 ? s->course_thumbs : kind == 1 ? s->course_logos : s->course_maps;
    auto it = map.find(src->gt3_label);
    if (it == map.end() && src->reverse) it = map.find(src->base_label);
    if (it == map.end()) return std::nullopt;
    return crop_sprite_locked(*s, it->second);
}

} // namespace gt4r
