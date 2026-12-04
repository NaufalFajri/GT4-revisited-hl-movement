#pragma once

// Bridge for reading Gran Turismo 3 cars directly from a GT3 .chd/.iso disc
// at runtime without pre-extracting or processing assets.

#include "disc/disc.h"
#include "formats/tex1.h"
#include "game/data/car_database.h"
#include "gt4r/formats/db/mod_cars.h"
#include "race/paint.h"
#include "vfs/vfs.h"

#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace gt4r {

namespace db {
class SpecDb;
}

struct Gt3CarSource {
    std::string gt3_label;
    std::string gt3_model;
    u16 sound_id = 0;
    u8 sound_variant = 0;
};

class Gt3Bridge {
public:
    // Opens a GT3 .chd or .iso disc image and parses its car database and paint colors.
    // Returns an error message on failure, or an empty string on success.
    std::string open(const std::string& path);

    const std::string& path() const { return path_; }
    const gt3r::DiscInfo& info() const { return disc_->info(); }
    const gt3r::data::CarDatabase& db() const { return db_; }
    gt3r::Vfs* vfs() const { return vfs_.get(); }

    // Converts GT3 cars into ModCarDef entries compatible with GT4's SpecDb,
    // and records their model/sound mapping by GT4 car label.
    std::vector<db::ModCarDef> build_mod_cars(db::SpecDb& gt4_db, const std::map<int, std::string>& makers);

    // Looks up a bridged GT3 car by its GT4 label ("gt3_...").
    const Gt3CarSource* find(const std::string& gt4_label) const;

    // Reads a GT3 car model directly from the GT3 disc (menu/cars/<id>, cars/night/<id>, or cars/day/<id>).
    std::optional<Bytes> read_car_model(const std::string& gt4_label, bool menu, bool night) const;

    // Reads GT3's race/brake.bin for CarVisual::build_gt3.
    std::optional<Bytes> read_brake_parts() const;

    // Extracts a car thumbnail (`logo = false`) or car logo (`logo = true`) from GT3's
    // arcade*.pmb / gt_mode*.pmb atlases on demand (nullopt if none exists on the disc).
    std::optional<gt3r::Tex1::Image> read_car_picture(const std::string& gt4_label, bool logo) const;
    std::optional<std::pair<float, float>> car_picture_size(const std::string& gt4_label, bool logo) const;

    size_t car_count() const { return sources_.size(); }

private:
    struct PmbSprite {
        std::string pmb_path;
        u32 image_index = 0;
        std::array<float, 8> uv{};
        float w = 0, h = 0;
    };
    void init_pictures_locked() const;
    std::optional<gt3r::Tex1::Image> crop_sprite_locked(const PmbSprite& sp) const;

    std::string path_;
    std::unique_ptr<gt3r::Disc> disc_;
    std::shared_ptr<gt3r::Vfs> vfs_;
    gt3r::data::CarDatabase db_;
    gt3r::race::CarColors colors_;
    mutable std::mutex mutex_;
    std::map<std::string, Gt3CarSource> sources_;
    mutable bool pictures_scanned_ = false;
    mutable std::map<std::string, PmbSprite> thumbs_, logos_;
    mutable std::map<std::pair<std::string, u32>, gt3r::Tex1::Image> atlas_cache_;
};

} // namespace gt4r
