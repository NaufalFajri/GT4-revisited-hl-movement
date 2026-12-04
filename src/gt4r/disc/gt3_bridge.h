#pragma once

// Bridge for reading Gran Turismo 3 and Gran Turismo Concept cars directly
// from .chd/.iso disc images at runtime without pre-extracting assets.

#include "disc/disc.h"
#include "formats/tex1.h"
#include "game/data/car_database.h"
#include "gt4r/formats/db/mod_cars.h"
#include "race/paint.h"
#include "vfs/vfs.h"
#include "video/ipu.h"

#include <array>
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

struct Gt3CourseSource {
    std::string gt3_label;
    std::string base_label;
    std::string gt3_path;
    u8 surface = 0;
    bool reverse = false;
};

struct BridgedCourseDef {
    std::string label;
    std::string base_label;
    std::string reverse_label;
    std::string name;
    std::string category; // "DirtAndSnowList", "CityCourseList", "RealCircuitList", or "RoadTrackList"
    u8 surface = 0;
    bool is_reverse = false;
    float length_m = 0;
    float height_m = 0;
};

class Gt3Bridge {
public:
    enum SlotIndex : size_t { kGt3 = 0, kConcept = 1, kSlotCount = 2 };

    // Opens a GT3 or GT Concept .chd/.iso disc image into the given slot.
    // Returns an error message on failure, or an empty string on success.
    std::string open_slot(size_t slot, const std::string& path);
    void close_slot(size_t slot);

    bool has_slot(size_t slot) const;
    bool slot_enabled(size_t slot) const;
    void set_slot_enabled(size_t slot, bool on);
    bool any_enabled() const;
    bool allow_duplicates() const;
    void set_allow_duplicates(bool on);

    const std::string& slot_path(size_t slot) const;
    const gt3r::DiscInfo* slot_info(size_t slot) const;
    size_t slot_car_count(size_t slot) const;
    std::vector<gt3r::Vfs*> fallback_vfs_list() const;

    // Converts enabled bridged discs' cars into ModCarDef entries compatible with GT4's SpecDb,
    // and records their model/sound mapping by GT4 car label.
    std::vector<db::ModCarDef> build_mod_cars(db::SpecDb& gt4_db, const std::map<int, std::string>& makers);

    // Looks up a bridged car by its GT4 label ("gt3_..." or "gtc_...").
    const Gt3CarSource* find(const std::string& gt4_label) const;

    // Reads a bridged car model directly from its disc (menu/cars/<id>, cars/night/<id>, or cars/day/<id>).
    std::optional<Bytes> read_car_model(const std::string& gt4_label, bool menu, bool night) const;

    // Reads race/brake.bin from an enabled bridged disc for CarVisual::build_gt3.
    std::optional<Bytes> read_brake_parts() const;

    // Reads a VFS file (e.g. "cameras/start.cam") from the bridged disc owning `gt4_course_label`
    // (or any enabled slot as fallback).
    std::optional<Bytes> read_disc_file_for_course(const std::string& gt4_course_label, const std::string& vfs_path) const;

    // Extracts a car thumbnail (`logo = false`) or car logo (`logo = true`) from the bridged disc's
    // .pmb atlases on demand (nullopt if none exists on the disc).
    std::optional<gt3r::Tex1::Image> read_car_picture(const std::string& gt4_label, bool logo) const;
    std::optional<std::pair<float, float>> car_picture_size(const std::string& gt4_label, bool logo) const;

    // Converts enabled bridged discs' courses into BridgedCourseDef entries,
    // and records their file/FMV/icon mapping by GT4 course label.
    std::vector<BridgedCourseDef> build_courses(db::SpecDb& gt4_db);
    const Gt3CourseSource* find_course(const std::string& gt4_label) const;
    std::optional<Bytes> read_course_file(const std::string& gt4_label) const;
    std::optional<std::pair<gt3r::Vfs*, std::string>> find_course_movie_vfs(const std::string& gt4_label) const;
    std::optional<Bytes> read_course_movie(const std::string& gt4_label) const;
    std::optional<gt3r::video::RgbaImage> read_course_still(const std::string& gt4_label) const;
    // kind: 0 = mini/icon, 1 = logo, 2 = map
    std::optional<gt3r::Tex1::Image> read_course_picture(const std::string& gt4_label, int kind) const;
    std::optional<std::pair<float, float>> course_picture_size(const std::string& gt4_label, int kind) const;

private:
    struct PmbSprite {
        std::string pmb_path;
        u32 image_index = 0;
        std::array<float, 8> uv{};
        float w = 0, h = 0;
    };

    struct Slot {
        std::string id;
        std::string label_prefix;
        bool enabled = true;
        std::string path;
        std::unique_ptr<gt3r::Disc> disc;
        std::shared_ptr<gt3r::Vfs> vfs;
        gt3r::data::CarDatabase db;
        gt3r::race::CarColors colors;
        std::map<u32, std::string> color_names;
        std::map<std::string, Gt3CarSource> sources;
        std::map<std::string, Gt3CourseSource> course_sources;
        mutable bool pictures_scanned = false;
        mutable std::map<std::string, PmbSprite> thumbs, logos;
        mutable std::map<std::string, PmbSprite> course_thumbs, course_logos, course_maps;
        mutable std::map<std::pair<std::string, u32>, gt3r::Tex1::Image> atlas_cache;
        mutable bool stills_loaded = false;
        mutable gt3r::video::CoursePreviews course_previews;
    };

    const Slot* find_slot_for_car_locked(const std::string& gt4_label, const Gt3CarSource** out_src = nullptr) const;
    const Slot* find_slot_for_course_locked(const std::string& gt4_label, const Gt3CourseSource** out_src = nullptr) const;
    void init_pictures_locked(const Slot& s) const;
    std::optional<gt3r::Tex1::Image> crop_sprite_locked(const Slot& s, const PmbSprite& sp) const;

    mutable std::mutex mutex_;
    bool allow_duplicates_ = false;
    std::array<Slot, kSlotCount> slots_{
        Slot{"gt3", "gt3_", true},
        Slot{"gtc", "gtc_", true},
    };
};

} // namespace gt4r
