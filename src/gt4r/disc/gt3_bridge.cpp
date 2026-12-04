#include "gt4r/disc/gt3_bridge.h"

#include "base/config.h"
#include "base/log.h"
#include "gt4r/formats/db/car_parts.h"
#include "gt4r/formats/db/specdb.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace gt4r {

namespace {

std::string sanitize_label(const std::string& gt3_label, const std::set<std::string>& used) {
    std::string base = "gt3_";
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

} // namespace

std::string Gt3Bridge::open(const std::string& path) {
    if (path.empty()) return "No GT3 disc image path.";
    try {
        disc_ = gt3r::Disc::open(path);
    } catch (const std::exception& e) {
        disc_.reset();
        return e.what();
    }
    vfs_ = std::make_shared<gt3r::Vfs>(&disc_->volume());
    if (!db_.load(*vfs_)) {
        const std::string err = db_.player_error();
        vfs_.reset();
        disc_.reset();
        return err.empty() ? "Could not read GT3 car database." : err;
    }
    colors_.load(*vfs_);
    path_ = path;
    sources_.clear();
    return {};
}

std::vector<db::ModCarDef> Gt3Bridge::build_mod_cars(db::SpecDb& gt4_db, const std::map<int, std::string>& makers) {
    std::lock_guard lock(mutex_);
    std::vector<db::ModCarDef> defs;
    sources_.clear();
    if (!vfs_) return defs;

    // Find a valid GT4 donor per drivetrain (0 FR, 1 FF, 2 4WD, 3 MR, 4 RR).
    std::string donors[5];
    std::string fallback_donor;
    const db::Table* dt_table = gt4_db.table("DRIVETRAIN");
    for (const db::CarEntry& c : gt4_db.cars()) {
        if (c.label.rfind("gt3_", 0) == 0 || gt4_db.mod_cars().def(c.label)) continue;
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
        LOG_WARN("GT3 bridge: no GT4 donor car found (gt4 cars: %zu)", gt4_db.cars().size());
        return defs;
    }

    std::map<std::string, std::string> gt4_makers;
    for (const auto& [_, name] : gt4_db.tuners()) gt4_makers[normalize_maker_key(name)] = name;
    for (const auto& [_, name] : makers) gt4_makers[normalize_maker_key(name)] = name;
    const std::string polyphony = match_maker("polyphony", gt4_makers);

    std::set<std::string> used_labels;
    for (const db::CarEntry& c : gt4_db.cars()) used_labels.insert(c.label);

    LOG_INFO("GT3 bridge: scanning %zu GT3 cars (donor=%s, fallback_brand=%s)", db_.cars().size(), fallback_donor.c_str(),
             polyphony.empty() ? "donor" : polyphony.c_str());

    size_t skipped_parts = 0, skipped_model = 0;
    for (const gt3r::data::Car& c : db_.cars()) {
        const auto body = db_.body(c.parts[5]);
        const auto chassis = db_.chassis(c.parts[3]);
        const auto engine = db_.engine(c.parts[6]);
        const auto dt = db_.drivetrain(c.parts[13]);
        const auto gear = db_.gearbox(c.parts[18]);
        if (!body || !chassis || !engine || !dt || !gear || body->model.empty()) {
            ++skipped_parts;
            continue;
        }

        // Verify the GT3 car's model actually exists on the GT3 disc.
        const std::string day_path = "cars/day/" + body->model;
        const std::string menu_path = "menu/cars/" + body->model;
        if (!vfs_->exists(day_path) && !vfs_->exists(menu_path)) {
            ++skipped_model;
            continue;
        }

        const std::string gt4_label = sanitize_label(c.label, used_labels);
        used_labels.insert(gt4_label);

        db::ModCarDef d;
        d.label = gt4_label;
        d.file = "gt3://" + c.label;
        d.mod = "gt3";
        d.name = fold_utf8_latin(!c.latin_name.empty() ? c.latin_name : c.name);
        if (d.name.empty()) d.name = c.label;
        d.maker = match_maker(c.maker, gt4_makers);
        if (d.maker.empty()) d.maker = polyphony;
        const u8 drive = dt->drive_type < 5 ? dt->drive_type : 0;
        d.donor = !donors[drive].empty() ? donors[drive] : fallback_donor;
        d.gt3_model = body->model;
        if (c.year > 0) d.year = c.year;
        d.price = (db_.language() == gt3r::Language::JP) ? c.price * 100u : c.price;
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

        if (const auto ft = db_.tire(gt3r::data::TableId::FrontTire, c.parts[22]))
            d.front_tire = read_gt3_tire_size(db_, ft->size);
        if (const auto rt = db_.tire(gt3r::data::TableId::RearTire, c.parts[23]))
            d.rear_tire = read_gt3_tire_size(db_, rt->size);

        if (const std::vector<u32>* pids = colors_.ids(body->model)) {
            const size_t count = std::min<size_t>(pids->size(), 64);
            for (size_t i = 0; i < count; ++i) {
                const u32 rgb = colors_.rgb((*pids)[i]);
                d.paints.push_back({"Color " + std::to_string(i + 1), {u8(rgb & 0xFFu), u8((rgb >> 8) & 0xFFu), u8((rgb >> 16) & 0xFFu)}});
            }
        }
        if (d.paints.empty()) d.paints.push_back({"Default", {200, 200, 200}});

        const gt3r::data::CarDatabase::EngineSound es = db_.engine_sound(c);
        sources_[gt4_label] = Gt3CarSource{c.label, body->model, engine->sound_id, es.variant};
        defs.push_back(std::move(d));
    }

    if (skipped_parts || skipped_model)
        LOG_INFO("GT3 bridge: skipped %zu (missing parts) + %zu (missing model)", skipped_parts, skipped_model);
    if (skipped_parts || skipped_model)
        LOG_INFO("GT3 bridge: skipped %zu (missing parts) + %zu (missing model)", skipped_parts, skipped_model);

    // Audit: check if any car model files under cars/day/ are not in db_.cars().
    std::set<std::string> used_models;
    for (const auto& [_, src] : sources_) used_models.insert(src.gt3_model);
    size_t unreferenced_models = 0;
    for (const std::string& m : vfs_->list_dir("cars/day/"))
        if (!used_models.count(m)) ++unreferenced_models;
    if (unreferenced_models)
        LOG_INFO("GT3 bridge: %zu model files in cars/day/ are not in GT3 paramdb", unreferenced_models);

    return defs;
}

const Gt3CarSource* Gt3Bridge::find(const std::string& gt4_label) const {
    std::lock_guard lock(mutex_);
    const auto it = sources_.find(gt4_label);
    return it != sources_.end() ? &it->second : nullptr;
}

std::optional<Bytes> Gt3Bridge::read_car_model(const std::string& gt4_label, bool menu, bool night) const {
    std::lock_guard lock(mutex_);
    if (!vfs_) return std::nullopt;
    const auto it = sources_.find(gt4_label);
    const Gt3CarSource* src = it != sources_.end() ? &it->second : nullptr;
    if (!src) return std::nullopt;
    if (menu) {
        if (std::optional<Bytes> b = vfs_->read("menu/cars/" + src->gt3_model)) return b;
        return vfs_->read("cars/day/" + src->gt3_model);
    }
    if (night) {
        if (std::optional<Bytes> b = vfs_->read("cars/night/" + src->gt3_model)) return b;
    }
    return vfs_->read("cars/day/" + src->gt3_model);
}

std::optional<Bytes> Gt3Bridge::read_brake_parts() const {
    std::lock_guard lock(mutex_);
    return vfs_ ? vfs_->read("race/brake.bin") : std::nullopt;
}

} // namespace gt4r
