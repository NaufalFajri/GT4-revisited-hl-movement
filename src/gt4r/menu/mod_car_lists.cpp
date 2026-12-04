// The mods' cars on the makers' lists (formats/db/mod_cars.h): Gran Turismo mode's dealers sell the cars of the script
// module NewCarData (projects/gtmode/<zone>_carlist: `<maker>_carlist`, the labels in the order shown, and `<maker>_carnum`,
// how many), which the dealer page hands to BuyCarRoot (gtmode's DealerRoot: NewCarData[dealer + "_carlist"]); Arcade's
// makers' pages show the cars of the module CarData (projects/arcade/<zone>_carlist), alike. A mod car joins the end of its
// maker's list as the file is read: Arcade's always, a dealer's when it is for sale.
//
// The mods' makers (formats/db/mod_makers.h) join the menus as the game's own dealers are made: their numbers on the program's
// makers' and tuners' lists (the cars' maker and brand), their names in the text "TunerName" (the pages' and the app's maker
// name; "TunerDoc" the country page's line about the maker, its description), a list of their cars beside the others' (`<key>_carlist`, `<key>_carnum`: made for a maker with cars), and in
// GTmodeProject's NationData each on its country's page: NationRoot (gtmode.adc) lists the dealers of NationData
// `<nation>_dealers` that have a list, the nation the one whose `<nation>2` is the maker's country code, `<key>` its hall
// (as `<nation>_hall`) and DealerData `<key>_subtuner` none; DealerRoot shows its logo (piece/tuner_logo/<key>.img), the
// country page its button (image/piece/tuner_logo2/<key>.png): the mod's pictures (ModMakers::picture). Arcade's makers'
// page (ArcadeProject::MakerRoot) lists MakerData `<nation>_makers` that have cars: the key goes on its country's.

#include "gt4r/disc/gt3_bridge.h"
#include "gt4r/formats/db/mod_cars.h"
#include "gt4r/formats/db/mod_makers.h"
#include "gt4r/menu/game_internal.h"
#include "gt4r/menu/runtime_internal.h"

#include "base/file.h"
#include "formats/png_reader.h"

#include <algorithm>
#include <map>
#include <set>

namespace gt4r::menu {

using script::Kind;
using script::Module;
using script::Value;

namespace {

void add_to(GameNatives& n, const std::shared_ptr<Module>& lists, bool for_sale_only) {
    Database& d = n.db();
    if (!d.db) return;
    const db::ModCars& mods = d.db->mod_cars();
    // A mod maker's list where it has a car to go on it.
    for (const db::ModMakerDef& m : d.db->mod_makers().makers()) {
        if (lists->find(m.key + "_carlist")) continue;
        bool any = false;
        for (const std::string& label : mods.labels()) {
            const db::ModCarDef* def = mods.def(label);
            const ByteSpan row = d.car_row(label);
            any = any || (def && (!for_sale_only || def->for_sale) && row.size() > 0x0F && row[0x0F] == m.maker);
        }
        if (any) lists->define(m.key + "_carlist", Value::array({})), lists->define(m.key + "_carnum", Value::integer(0));
    }
    for (const std::string& label : mods.labels()) {
        const db::ModCarDef* def = mods.def(label);
        const ByteSpan row = d.car_row(label);
        if (!def || (for_sale_only && !def->for_sale) || row.size() < 0x18) continue;
        const auto maker = d.names.makers.find(row[0x0F]);
        const std::shared_ptr<script::Variable> list = maker == d.names.makers.end() ? nullptr : lists->find(maker->second + "_carlist");
        std::vector<Value>* items = list ? list->value.items() : nullptr;
        if (!items) {
            n.rt.note("mod car " + label + ": no list of its maker's cars in " + lists->path());
            continue;
        }
        bool there = false;
        for (const Value& v : *items) there = there || v.as_string() == label;
        if (there) continue;
        items->push_back(Value::string(label));
        if (const std::shared_ptr<script::Variable> count = lists->find(maker->second + "_carnum"); count && count->value.kind == Kind::Int)
            count->value = Value::integer(count->value.i + 1);
    }
}

// The mods' makers on their countries' pages of GTmodeProject's NationData (and DealerData), once each.
void add_mod_makers_to_nations(GameNatives& n) {
    Database& d = n.db();
    if (!d.db || d.db->mod_makers().empty()) return;
    script::Vm& vm = n.rt.vm();
    // Arcade's makers' page (ArcadeProject::MakerRoot): MakerData `<nation>_makers` per nation, the nation of a country code by
    // the page's own pairs of lists (`<region>_nation_list` and `_nation_list2`: "usa" beside "US"), else the nation most of
    // whose makers' cars are of that country.
    if (const std::shared_ptr<Module> makers = vm.lookup("ArcadeProject::MakerData").as<Module>())
        if (const std::shared_ptr<Module> page = vm.lookup("ArcadeProject::MakerRoot").as<Module>())
            for (const db::ModMakerDef& m : d.db->mod_makers().makers()) {
                std::string nation;
                for (const auto& [name, v] : page->members) {
                    if (!nation.empty() || name.size() < 13 || name.compare(name.size() - 13, 13, "_nation_list2") != 0 || !v) continue;
                    const std::shared_ptr<script::Variable> names = page->find(name.substr(0, name.size() - 1));
                    const std::vector<Value>* codes = v->value.items();
                    const std::vector<Value>* keys = names ? names->value.items() : nullptr;
                    for (size_t i = 0; codes && keys && i < codes->size() && i < keys->size(); ++i)
                        if ((*codes)[i].kind == Kind::String && (*codes)[i].as_string() == m.country) nation = (*keys)[i].to_string();
                }
                if (nation.empty() && m.country_number >= 0) { // (the Japanese disc's page names its nations alone: the row whose makers' cars are mostly of the country)
                    std::map<std::string, int> country_of; // a maker's key -> its cars' country
                    for (const db::CarEntry& c : d.cars)
                        if (const ByteSpan row = d.car_row(c.label); row.size() > 0x0F)
                            if (const auto k = d.names.makers.find(row[0x0F]); k != d.names.makers.end()) country_of.emplace(k->second, row[0x0E]);
                    float best = 0;
                    for (const auto& [name, v] : makers->members) {
                        if (name.size() < 8 || name.compare(name.size() - 7, 7, "_makers") != 0 || !v || !v->value.items() || v->value.items()->empty()) continue;
                        int of = 0;
                        for (const Value& x : *v->value.items())
                            if (const auto it = country_of.find(x.to_string()); it != country_of.end() && it->second == m.country_number) ++of;
                        if (const float share = float(of) / float(v->value.items()->size()); share > best) best = share, nation = name.substr(0, name.size() - 7);
                    }
                }
                const std::shared_ptr<script::Variable> list = nation.empty() ? nullptr : makers->find(nation + "_makers");
                std::vector<Value>* items = list ? list->value.items() : nullptr;
                if (!items) continue;
                if (std::none_of(items->begin(), items->end(), [&](const Value& x) { return x.kind == Kind::String && x.as_string() == m.key; }))
                    items->push_back(Value::string(m.key));
            }
    const std::shared_ptr<Module> nations = vm.lookup("GTmodeProject::NationData").as<Module>();
    const std::shared_ptr<Module> dealers = vm.lookup("GTmodeProject::DealerData").as<Module>();
    if (!nations) return;
    for (const db::ModMakerDef& m : d.db->mod_makers().makers()) {
        if (nations->find(m.key)) continue;
        std::string nation;
        for (const auto& [name, v] : nations->members)
            if (name.size() > 1 && name.back() == '2' && v && v->value.kind == Kind::String && v->value.as_string() == m.country && nations->find(name.substr(0, name.size() - 1) + "_dealers"))
                nation = name.substr(0, name.size() - 1);
        if (nation.empty()) {
            n.rt.note("mod maker " + m.key + ": no country page of " + m.country);
            continue;
        }
        const std::shared_ptr<script::Variable> list = nations->find(nation + "_dealers");
        if (std::vector<Value>* items = list->value.items()) items->push_back(Value::string(m.key));
        const std::shared_ptr<script::Variable> hall = nations->find(nation + "_hall");
        nations->define(m.key, hall ? hall->value : Value{});
        if (dealers && !dealers->find(m.key + "_subtuner")) dealers->define(m.key + "_subtuner", Value{});
    }
}

} // namespace

std::optional<std::pair<float, float>> mod_picture_size(Runtime& rt, const std::string& path) {
    if (const Gt3Bridge* gt3 = rt.config().gt3_bridge) {
        std::string_view p(path);
        while (!p.empty() && p[0] == '/') p.remove_prefix(1);
        if (p.rfind("image/", 0) == 0) p.remove_prefix(6);
        if (p.rfind("piece/", 0) == 0) {
            p.remove_prefix(6);
            if (const size_t slash = p.find('/'); slash != std::string_view::npos) {
                const std::string_view folder = p.substr(0, slash);
                std::string_view file = p.substr(slash + 1);
                if (const size_t dot = file.rfind('.'); dot != std::string_view::npos) file = file.substr(0, dot);
                const std::string label(file);
                auto fit_box = [](std::optional<std::pair<float, float>> sz, float mw, float mh) {
                    if (sz && (sz->first > mw || sz->second > mh)) {
                        const float s = std::min(mw / sz->first, mh / sz->second);
                        sz->first *= s, sz->second *= s;
                    }
                    return sz;
                };
                if (gt3->find(label)) {
                    if (folder == "car_mini" || folder == "car_pict") return gt3->car_picture_size(label, false);
                    if (folder == "car_logo" || folder == "car_logo2") return fit_box(gt3->car_picture_size(label, true), 200.0f, 64.0f);
                    return std::nullopt;
                }
                if (gt3->find_course(label)) {
                    if (folder == "crs_mini" || folder == "crs_thumb") return gt3->course_picture_size(label, 0);
                    if (folder == "crs_logo" || folder == "crs_logo2") return fit_box(gt3->course_picture_size(label, 1), 200.0f, 64.0f);
                    if (folder == "crs_map") return fit_box(gt3->course_picture_size(label, 2), 120.0f, 90.0f);
                    return std::nullopt;
                }
            }
        }
    }
    const std::shared_ptr<GameNatives> n = natives_of(rt);
    if (!n || !n->db().db) return std::nullopt;
    const std::optional<db::ModPicture> p = n->db().db->mod_picture(path);
    if (!p || p->png.empty() || !p->disc.empty()) return std::nullopt; // (a mod car's picture takes its stand-in's size)
    try {
        if (const std::optional<Bytes> file = gt3r::read_host_file(p->png)) {
            const gt3r::PngImage png = gt3r::decode_png(*file, 2048);
            if (png.width && png.height) return std::pair{float(png.width), float(png.height)};
        }
    } catch (const std::exception&) {
    }
    return std::nullopt;
}

void use_mod_makers(Database& d) {
    if (!d.db) return;
    for (const db::ModMakerDef& m : d.db->mod_makers().makers()) {
        d.names.makers[m.maker] = m.key, d.names.tuners[m.tuner] = m.key;
        if (d.rt) d.rt->add_text("TunerName", m.key, m.name), d.rt->add_text("TunerDoc", m.key, m.description.empty() ? m.name : m.description);
    }
}

void add_mod_cars_to_lists(GameNatives& n, const std::shared_ptr<Module>& into) {
    if (!into) return;
    std::vector<std::weak_ptr<Module>>& kept = n.db().car_lists;
    if (std::none_of(kept.begin(), kept.end(), [&](const std::weak_ptr<Module>& m) { return m.lock() == into; })) kept.push_back(into);
    // Gran Turismo mode's dealers (the cars for sale), Arcade's makers' pages (every car).
    for (const auto& [name, for_sale_only] : {std::pair<const char*, bool>{"NewCarData", true}, {"CarData", false}})
        if (const std::shared_ptr<script::Variable> data = into->find(name))
            if (const std::shared_ptr<Module> lists = data->value.as<Module>()) add_to(n, lists, for_sale_only);
}

void add_mod_makers_to_menus(GameNatives& n) { add_mod_makers_to_nations(n); }

void add_mod_courses_to_lists(GameNatives& n) {
    Database& d = n.db();
    if (!d.db || d.db->extra_courses().empty()) return;
    script::Vm& vm = n.rt.vm();

    if (const std::shared_ptr<Module> acd = vm.lookup("ArcadeProject::CourseData").as<Module>()) {
        const std::shared_ptr<script::Variable> all_lv = acd->find("all_crslist");
        std::vector<Value>* all_rows = all_lv ? all_lv->value.items() : nullptr;

        std::shared_ptr<script::Instance> template_inst;
        if (all_rows && !all_rows->empty()) template_inst = (*all_rows)[0].as<script::Instance>();
        if (!template_inst) {
            if (const auto lv = acd->find("road_crslist"); lv && lv->value.items() && !lv->value.items()->empty())
                template_inst = (*lv->value.items())[0].as<script::Instance>();
        }
        if (template_inst && template_inst->cls) {
            auto arcade_list_for = [&](const std::string& cat) -> std::vector<Value>* {
                const char* key = nullptr;
                if (cat == "RealCircuitList") key = "real_crslist";
                else if (cat == "RoadTrackList") key = "road_crslist";
                else if (cat == "CityCourseList") key = "city_crslist";
                else if (cat == "DirtAndSnowList") key = "dirt_crslist";
                if (!key) return nullptr;
                const std::shared_ptr<script::Variable> lv = acd->find(key);
                return lv ? lv->value.items() : nullptr;
            };
            auto has_code = [](const std::vector<Value>& rows, const std::string& code) {
                for (const Value& r : rows) {
                    if (auto inst = r.as<script::Instance>()) {
                        const auto it = inst->attributes.find("code");
                        if (it != inst->attributes.end() && it->second && it->second->value.as_string() == code) return true;
                    }
                }
                return false;
            };
            for (const BridgedCourseDef& c : d.db->extra_courses()) {
                if (d.rt) {
                    d.rt->add_text("CourseName", c.label, c.name);
                    d.rt->add_text("CourseNameCaption", c.label, c.name);
                }
                if (c.is_reverse) continue;
                std::vector<Value>* cat_rows = arcade_list_for(c.category);
                if (!cat_rows) continue;
                Value obj = template_inst->cls->make_object();
                if (auto inst = obj.as<script::Instance>()) {
                    for (const auto& [ak, av] : template_inst->attributes) {
                        if (av) inst->attributes[ak] = std::make_shared<script::Variable>(av->value);
                    }
                    auto set_attr = [&](const char* k, Value val) {
                        auto it = inst->attributes.find(k);
                        if (it != inst->attributes.end() && it->second) it->second->value = std::move(val);
                        else inst->attributes[k] = std::make_shared<script::Variable>(std::move(val));
                    };
                    set_attr("code", Value::string(c.label));
                    set_attr("has_reverse", Value::integer(!c.reverse_label.empty() ? 1 : 0));
                    set_attr("can_arcade", Value::integer(1));
                    set_attr("can_splitbattle", Value::integer(0));
                    set_attr("height", Value::number(c.height_m));
                    set_attr("length", Value::number(c.length_m));
                }
                if (!has_code(*cat_rows, c.label)) cat_rows->push_back(obj);
                if (all_rows && !has_code(*all_rows, c.label)) all_rows->push_back(obj);
            }
        }
    }

    if (const std::shared_ptr<Module> event_data = vm.lookup("GTmodeProject::EventData").as<Module>()) {
        for (const BridgedCourseDef& c : d.db->extra_courses()) {
            if (c.is_reverse) continue;
            const std::shared_ptr<script::Variable> lv = event_data->find(c.category);
            std::vector<Value>* rows = lv ? lv->value.items() : nullptr;
            if (!rows) continue;
            bool exists = false;
            for (const Value& row : *rows) {
                if (const std::vector<Value>* pair = row.items(); pair && !pair->empty() && (*pair)[0].as_string() == c.label) {
                    exists = true;
                    break;
                }
            }
            if (exists) continue;
            std::vector<Value> pair;
            pair.push_back(Value::string(c.label));
            if (!c.reverse_label.empty()) pair.push_back(Value::string(c.reverse_label));
            rows->push_back(Value::array(std::move(pair)));
        }
    }

    if (const std::shared_ptr<Module> course_data = vm.lookup("BootProject::CourseData").as<Module>()) {
        std::shared_ptr<script::Instance> template_inst;
        for (const auto& [_, v] : course_data->members) {
            if (v && v->value.kind == Kind::Object) {
                if (auto inst = v->value.as<script::Instance>()) {
                    template_inst = inst;
                    break;
                }
            }
        }
        if (template_inst && template_inst->cls) {
            for (const BridgedCourseDef& c : d.db->extra_courses()) {
                if (d.rt) {
                    d.rt->add_text("CourseName", c.label, c.name);
                    d.rt->add_text("CourseNameCaption", c.label, c.name);
                }
                if (course_data->find(c.label)) continue;
                Value obj = template_inst->cls->make_object();
                if (auto inst = obj.as<script::Instance>()) {
                    for (const auto& [k, av] : template_inst->attributes) {
                        if (av) inst->attributes[k] = std::make_shared<script::Variable>(av->value);
                    }
                    auto set_attr = [&](const char* k, Value val) {
                        auto it = inst->attributes.find(k);
                        if (it != inst->attributes.end() && it->second) it->second->value = std::move(val);
                        else inst->attributes[k] = std::make_shared<script::Variable>(std::move(val));
                    };
                    set_attr("code", Value::string(c.label));
                    set_attr("has_reverse", Value::integer(!c.reverse_label.empty() ? 1 : 0));
                    if (c.length_m > 0) set_attr("length", Value::number(c.length_m));
                }
                course_data->define(c.label, std::move(obj));
            }
        }
    }
}

static void garage_without(GameState& s, const std::map<std::string, u64>& gone) {
    for (size_t i = 0; i < s.garage.size(); ++i) {
        GarageEntry& e = s.garage[i];
        const auto it = gone.find(e.car);
        if (e.car.empty() || it == gone.end()) continue;
        // (its words as the save writes a car's, kept as a car the database lacks is: save/game_data.cpp)
        e.kept_flags = (e.kept_flags & ~(u64(0x7FFFFFF) | (u64(0x1FFF) << 32))) | u64(e.used) | u64(e.record.has_value()) << 1 | u64(e.paint & 0x7F) << 2 |
                       u64(e.power & 0x3FFFF) << 9 | u64(e.weight & 0x1FFF) << 32;
        e.kept_day = (e.kept_day & 0xFF000000u) | ((e.day - GameState::kFirstDay) & 0xFFFFFF);
        e.kept_rank = (e.kept_rank & ~u64(0x3FF)) | u64(e.ride_rank & 0x3FF);
        e.missing_code = it->second, e.car.clear(), e.used = false;
        if (s.riding_car == int(i)) s.riding_missing = int(i), s.riding_car = -1;
    }
    for (const auto& [label, code] : gone) s.available_cars.erase(label);
}

static void garage_with(GameState& s, Database& d) {
    const db::Labels* cars = d.db->labels("GENERIC_CAR");
    if (!cars) return;
    for (size_t i = 0; i < s.garage.size(); ++i) {
        GarageEntry& e = s.garage[i];
        if (!e.missing() || (e.missing_code >> 32) != 0) continue;
        const std::string* label = cars->label(u32(e.missing_code));
        if (!label) continue;
        e.car = *label, e.missing_code = ~u64(0);
        e.used = e.kept_flags & 1, e.paint = int((e.kept_flags >> 2) & 0x7F), e.power = u32((e.kept_flags >> 9) & 0x3FFFF), e.weight = u32((e.kept_flags >> 32) & 0x1FFF);
        e.day = GameState::kFirstDay + (e.kept_day & 0xFFFFFF), e.ride_rank = int(e.kept_rank & 0x3FF);
        if (s.riding_car < 0 && s.riding_missing == int(i)) s.riding_car = int(i), s.riding_missing = -1;
    }
}

// The labels out of the makers' lists of a script file (NewCarData's, CarData's), their counts down; a mod maker's list left
// empty goes (its dealer leaves its country's page).
static void remove_from_lists(Database& d, const std::shared_ptr<Module>& into, const std::set<std::string>& gone) {
    for (const char* name : {"NewCarData", "CarData"}) {
        const std::shared_ptr<script::Variable> data = into->find(name);
        const std::shared_ptr<Module> lists = data ? data->value.as<Module>() : nullptr;
        if (!lists) continue;
        std::vector<std::string> emptied;
        for (auto& [key, v] : lists->members) {
            if (key.size() < 8 || key.compare(key.size() - 8, 8, "_carlist") != 0 || !v) continue;
            std::vector<Value>* items = v->value.items();
            if (!items) continue;
            const size_t before = items->size();
            std::erase_if(*items, [&](const Value& x) { return x.kind == Kind::String && gone.count(x.as_string()) > 0; });
            if (items->size() == before) continue;
            const std::string maker = key.substr(0, key.size() - 8);
            if (const std::shared_ptr<script::Variable> count = lists->find(maker + "_carnum"); count && count->value.kind == Kind::Int)
                count->value = Value::integer(s32(items->size()));
            if (items->empty() && d.db->mod_makers().by_key(maker)) emptied.push_back(maker);
        }
        for (const std::string& m : emptied) lists->members.erase(m + "_carlist"), lists->members.erase(m + "_carnum");
    }
}

std::vector<std::string> refresh_mod_cars(Runtime& rt) {
    const std::shared_ptr<GameNatives> n = natives_of(rt);
    if (!n) return {};
    Database& d = n->db();
    if (!d.db) return {};
    // A mod switched off or removed: its cars out of the database, the makers' lists and the garage (kept in the save as a car
    // the database lacks is when the game is loaded).
    std::map<std::string, u64> codes;
    if (const db::Labels* cars = d.db->labels("GENERIC_CAR"))
        for (const std::string& label : d.db->mod_cars().labels())
            if (const std::optional<u32> id = cars->id(label)) codes[label] = u64(*id);
    if (const std::vector<std::string> removed = d.db->remove_mod_cars(); !removed.empty()) {
        std::map<std::string, u64> gone;
        for (const std::string& l : removed)
            if (const auto it = codes.find(l); it != codes.end()) gone[l] = it->second;
        const std::set<std::string> labels(removed.begin(), removed.end());
        d.cars = d.db->cars();
        d.by_label.clear();
        for (size_t i = 0; i < d.cars.size(); ++i) d.by_label[d.cars[i].label] = i;
        for (const std::string& l : removed) d.specs.erase(l), d.stock_figures_.erase(l);
        for (const std::weak_ptr<Module>& m : std::vector<std::weak_ptr<Module>>(d.car_lists))
            if (const std::shared_ptr<Module> into = m.lock()) remove_from_lists(d, into, labels);
        garage_without(rt.game(), gone);
        rt.note("mod cars taken out: " + std::to_string(removed.size()));
    }
    std::vector<std::string> added = d.db->add_mod_cars();
    if (added.empty()) return added;
    garage_with(rt.game(), d); // (a car of the garage the database lacked: there again)
    use_mod_makers(d); // (a mod's makers installed since)
    add_mod_makers_to_nations(*n);
    d.cars = d.db->cars();
    d.by_label.clear();
    for (size_t i = 0; i < d.cars.size(); ++i) d.by_label[d.cars[i].label] = i;
    for (const std::string& l : added) d.specs.erase(l), d.stock_figures_.erase(l); // (asked for before: none then)
    std::vector<std::weak_ptr<Module>> lists = d.car_lists;
    for (const std::weak_ptr<Module>& m : lists)
        if (const std::shared_ptr<Module> into = m.lock()) add_mod_cars_to_lists(*n, into);
    add_mod_courses_to_lists(*n);
    rt.note("mod cars added: " + std::to_string(added.size()));
    return added;
}

} // namespace gt4r::menu
