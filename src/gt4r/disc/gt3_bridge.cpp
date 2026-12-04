#include "gt4r/disc/gt3_bridge.h"

#include "base/config.h"
#include "base/log.h"
#include "gt4r/formats/db/car_parts.h"
#include "gt4r/formats/db/mod_makers.h"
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

std::string match_maker(const std::string& gt3_maker, const std::map<std::string, std::string>& gt4_makers) {
    if (gt3_maker.empty()) return {};
    const std::string low = gt3r::to_lower(gt3_maker);
    if (const auto it = gt4_makers.find(low); it != gt4_makers.end()) return it->second;

    std::string underscored = low;
    for (char& c : underscored)
        if (c == ' ' || c == '-') c = '_';
    if (const auto it = gt4_makers.find(underscored); it != gt4_makers.end()) return it->second;

    static const std::pair<const char*, const char*> kAliases[] = {
        {"mercedes-benz", "mercedes"},
        {"vw", "volkswagen"},
        {"mine's", "mines"},
        {"tom's", "toms"},
        {"gm", "chevrolet"},
        {"tickford", "fpv"},
    };
    for (const auto& [k, v] : kAliases)
        if (low == k)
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
    for (const auto& [_, name] : gt4_db.tuners()) gt4_makers[gt3r::to_lower(name)] = name;
    for (const auto& [_, name] : makers) gt4_makers[gt3r::to_lower(name)] = name;

    // Register any GT3-only brands (such as NOMAD, Lamborghini, etc.) via ModMakers
    // so they appear under their own brand instead of falling back to the donor's maker.
    std::vector<db::ModMakerDef> extra_makers;
    std::set<std::string> seen_extra_makers;
    for (const gt3r::data::Car& c : db_.cars()) {
        if (c.maker.empty()) continue;
        if (!match_maker(c.maker, gt4_makers).empty()) continue;
        const std::string key = db::maker_match_key(c.maker);
        if (key.empty() || !seen_extra_makers.insert(key).second) continue;
        db::ModMakerDef mm;
        mm.key = key;
        mm.name = c.maker;
        mm.country = "JP";
        mm.mod = "gt3";
        mm.file = "gt3://" + key;
        extra_makers.push_back(std::move(mm));
    }
    if (!extra_makers.empty()) gt4_db.add_extra_makers(std::move(extra_makers));

    std::set<std::string> used_labels;
    for (const db::CarEntry& c : gt4_db.cars()) used_labels.insert(c.label);

    LOG_INFO("GT3 bridge: scanning %zu GT3 cars (donor=%s)", db_.cars().size(), fallback_donor.c_str());

    for (const gt3r::data::Car& c : db_.cars()) {
        if (c.bytes.size() > 0xF7 && !gt3r::data::car_region_offered(c.bytes[0xF7], db_.language())) continue;

        const auto body = db_.body(c.parts[5]);
        const auto chassis = db_.chassis(c.parts[3]);
        const auto engine = db_.engine(c.parts[6]);
        const auto dt = db_.drivetrain(c.parts[13]);
        const auto gear = db_.gearbox(c.parts[18]);
        if (!body || !chassis || !engine || !dt || !gear || body->model.empty()) continue;

        // Verify the GT3 car's model actually exists on the GT3 disc.
        const std::string day_path = "cars/day/" + body->model;
        const std::string menu_path = "menu/cars/" + body->model;
        if (!vfs_->exists(day_path) && !vfs_->exists(menu_path)) continue;

        const std::string gt4_label = sanitize_label(c.label, used_labels);
        used_labels.insert(gt4_label);

        db::ModCarDef d;
        d.label = gt4_label;
        d.file = "gt3://" + c.label;
        d.mod = "gt3";
        d.name = !c.latin_name.empty() ? c.latin_name : c.name;
        if (d.name.empty()) d.name = c.label;
        d.maker = match_maker(c.maker, gt4_makers);
        if (d.maker.empty() && !c.maker.empty()) d.maker = c.maker;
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
