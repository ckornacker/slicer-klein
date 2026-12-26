#include "Forms.hpp"
#include "application/Geometry.hpp"
#include <algorithm>
#include <cmath>

namespace Slic3r::Gnome {
using namespace App;
namespace {
using Parts = std::vector<Part>;
bool editing(GtkWindow* win)
{
    auto w = gtk_window_get_focus(win);
    return w && (GTK_IS_EDITABLE(w) || GTK_IS_TEXT_VIEW(w));
}

} // namespace
void Window::mesh_job(std::function<Parts(Parts)> operation, bool arrange)
{
    auto snapshot = project();
    job(_("Editing model…"), [this, p = std::move(snapshot), operation, arrange]() mutable {
        auto& plate    = p.plate();
        auto  selected = plate.chosen();
        auto  changed  = operation(selected);
        if (changed.empty())
            throw std::runtime_error(_("No geometry remains."));
        bool lost_paint = std::any_of(selected.begin(), selected.end(), [](auto& p) { return !p.facets.empty(); }) &&
                          std::none_of(changed.begin(), changed.end(), [](auto& p) { return !p.facets.empty(); }) &&
                          selected.front().mesh != changed.front().mesh;
        int target = plate.selected;
        for (int i : plate.additional)
            target = std::min(i, target);
        if (target < 0)
            target = plate.parts.size();
        plate.remove_selected();
        plate.parts.insert(plate.parts.begin() + target, changed.begin(), changed.end());
        plate.choose(target);
        if (arrange)
            plate.arrange(profiles->machine(p).bed, spacing, auto_rotate);
        return [this, p = std::move(p), lost_paint]() mutable {
            if (lost_paint) {
                Form f(_("Remove Surface Painting?"), 270);
                f.group(_("The triangles have changed"), _("This edit will remove the painted regions. You can undo it to restore them."));
                f.show(window(), _("Apply Edit"), [this, p = std::move(p)]() mutable {
                    edit(std::move(p));
                    view.fit(true);
                });
            } else {
                edit(std::move(p));
                view.fit(true);
            }
        };
    });
}

void Window::bind_editor()
{
    action("select-all", "<Control>a", [this] {
        if (editing(window()))
            return;
        auto& pl = history.project.plate();
        pl.choose(0);
        for (int i = 1; i < int(pl.parts.size()); i++)
            pl.additional.insert(i);
        refresh();
    });
    action("copy", "<Control>c", [this] {
        if (editing(window()))
            return;
        clipboard = project().plate().chosen();
        refresh();
        toast(_("Models copied"));
    });
    action("cut-selection", "<Control>x", [this] {
        if (editing(window()))
            return;
        auto p    = project();
        clipboard = p.plate().chosen();
        p.plate().remove_selected();
        edit(std::move(p));
    });
    action("paste", "<Control>v", [this] {
        if (!editing(window()))
            add(clipboard);
    });
    action("organize", nullptr, [this] {
        Form f(_("Models on This Plate"), 570);
        f.group(_("Selection and printing"),
                _("Select several models to move or edit them together. Disabled models stay in the project."));
        struct Row
        {
            GtkWidget *name, *selected, *print;
        };
        std::vector<Row> controls;
        auto&            pl = project().plate();
        for (size_t i = 0; i < pl.parts.size(); i++) {
            auto& part   = pl.parts[i];
            auto  name   = f.text(std::to_string(i + 1) + " · " + _("Name"), part.name);
            auto  toggle = f.toggle(_("Selected"), pl.includes(i));
            auto  print  = f.toggle(_("Print this model"), part.printable);
            gtk_widget_set_sensitive(name, !pl.locked);
            gtk_widget_set_sensitive(print, !pl.locked);
            controls.push_back({name, toggle, print});
        }
        f.show(window(), _("Apply"), [this, controls] {
            auto  p  = project();
            auto& pl = p.plate();
            pl.choose(-1);
            bool updated = false;
            for (size_t i = 0; i < controls.size(); ++i) {
                auto [name, selected, print] = controls[i];
                auto& part                   = pl.parts[i];
                if (active(selected))
                    pl.choose(i, true);
                if (content(name).empty())
                    throw std::runtime_error(_("Enter a model name."));
                updated |= part.name != content(name) || part.printable != active(print);
                part.name      = content(name);
                part.printable = active(print);
            }
            if (updated)
                edit(std::move(p));
            else {
                history.project.plate() = std::move(pl);
                refresh();
            }
        });
    });
    action("earlier", nullptr, [this] {
        auto  p  = project();
        auto& pl = p.plate();
        auto  i  = pl.selected;
        std::rotate(pl.parts.begin(), pl.parts.begin() + i, pl.parts.begin() + i + 1);
        pl.choose(0);
        edit(std::move(p));
        toast(_("Model moved to the start of the print order"));
    });
    action("copies", nullptr, [this] {
        Form f(_("Copy Model"), 350);
        f.group(_("Copies"), _("Arrange the new copies with the other models on this plate."));
        auto count = f.number(_("Additional copies"), 1, 500, 1, 1);
        auto fill  = f.toggle(_("Fill remaining space"), false);
        changed(fill, "active", [=] { gtk_widget_set_sensitive(count, !active(fill)); });
        f.show(window(), _("Copy"), [=] {
            auto  p     = project();
            auto& pl    = p.plate();
            auto  part  = *pl.selection();
            auto  bed   = profiles->machine(p).bed;
            int   n     = active(fill) ? 500 : number(count);
            auto  start = pl.parts.size();
            for (int i = 0; i < n; ++i) {
                pl.parts.push_back(part);
                if (active(fill)) {
                    pl.arrange(bed, spacing, auto_rotate);
                    if (!pl.issue(bed).empty()) {
                        pl.parts.pop_back();
                        break;
                    }
                }
            }
            if (start == pl.parts.size())
                throw std::runtime_error(_("There is no room for another copy."));
            pl.arrange(bed, spacing, auto_rotate);
            pl.choose(pl.parts.size() - 1);
            edit(std::move(p));
            view.fit();
        });
    });
    action("packing", nullptr, [this] {
        Form f(_("Arrange Models"), 400);
        f.group(_("Layout"), _("Apply to all models on the active plate."));
        auto gap        = f.number(_("Space between models (mm)"), .1, 100, .1, spacing);
        auto rotate     = f.toggle(_("Allow quarter turns"), auto_rotate);
        auto distribute = f.toggle(_("Use extra plates if needed"), false);
        f.show(window(), _("Arrange"), [=] {
            auto p   = project();
            auto bed = profiles->machine(p).bed;
            if (active(distribute))
                p.distribute(bed, number(gap), active(rotate));
            else
                p.plate().arrange(bed, number(gap), active(rotate));
            spacing     = number(gap);
            auto_rotate = active(rotate);
            edit(std::move(p));
            view.fit();
        });
    });
    action("duplicate-plate", nullptr, [this] {
        auto p  = project();
        auto pl = p.plate();
        pl.name += " " + std::string(_("Copy"));
        pl.locked = false;
        p.active  = p.plates.size();
        p.plates.push_back(std::move(pl));
        edit(std::move(p));
    });
    action("first-plate", nullptr, [this] {
        auto p = project();
        std::rotate(p.plates.begin(), p.plates.begin() + p.active, p.plates.begin() + p.active + 1);
        p.active = 0;
        edit(std::move(p));
    });
    action("lock", nullptr, [this] {
        auto p           = project();
        p.plate().locked = !p.plate().locked;
        toast(p.plate().locked ? _("Plate locked") : _("Plate unlocked"));
        edit(std::move(p));
    });
    action("plate-options", nullptr, [this] {
        auto& pl = project().plate();
        Form  f(_("Plate Settings"), 480);
        f.group(pl.name, _("These choices apply only to this plate. Check toolhead clearance for sequential printing."));
        std::vector<std::string> surfaces = {"Textured PEI Plate", "High Temp Plate", "Cool Plate"};
        auto bed  = f.choice(_("Surface"), surfaces, std::find(surfaces.begin(), surfaces.end(), pl.bed_type) - surfaces.begin());
        auto seq  = f.choice(_("Print order"), {_("Use print setup"), _("By layer"), _("By object")},
                            pl.overrides.count("print_sequence") ? (pl.overrides.at("print_sequence") == "by object" ? 2 : 1) : 0);
        auto vase = f.choice(_("Spiral vase"), {_("Use print setup"), _("Off"), _("On")},
                             pl.overrides.count("spiral_mode") ? (pl.overrides.at("spiral_mode") == "1" ? 2 : 1) : 0);
        f.show(window(), _("Apply"), [=] {
            auto  p     = project();
            auto& pl    = p.plate();
            pl.bed_type = surfaces.at(index_of(bed));
            auto set    = [&](auto row, auto key, auto a, auto b) {
                if (index_of(row))
                    pl.overrides[key] = index_of(row) == 1 ? a : b;
                else
                    pl.overrides.erase(key);
            };
            set(seq, "print_sequence", "by layer", "by object");
            set(vase, "spiral_mode", "0", "1");
            profiles->validate(p);
            edit(std::move(p));
        });
    });
    action("shape", nullptr, [this] {
        Form f(_("Add Shape"), 390);
        f.group(_("Dimensions"));
        auto type   = f.choice(_("Shape"), {_("Box"), _("Cylinder"), _("Sphere"), _("Cone")});
        auto width  = f.number(_("Width or diameter (mm)"), .1, 1000, .1, 20);
        auto height = f.number(_("Height (mm)"), .1, 1000, .1, 20);
        changed(type, "selected", [=] { gtk_widget_set_sensitive(height, index_of(type) != 2); });
        f.show(window(), _("Add"), [=] { add({primitive(Shape(index_of(type)), number(width), number(height))}); });
    });
    action("lettering", nullptr, [this] {
        Form f(_("Add Text"), 450);
        f.group(_("Raised lettering"), _("Place text on its own or center it on the top surface of a solid model."));
        auto text   = f.text(_("Text"), "");
        auto height = f.number(_("Letter height (mm)"), 1, 200, .1, 10);
        auto depth  = f.number(_("Thickness (mm)"), .1, 50, .1, 1);
        auto mode   = f.choice(_("Placement"), {_("New model"), _("Emboss"), _("Engrave")});
        gtk_widget_set_sensitive(mode, project().plate().selected >= 0 && project().plate().additional.empty());
        f.show(window(), _("Add"), [=] {
            auto  word = content(text);
            float h = number(height), d = number(depth);
            auto  choice = index_of(mode);
            if (!choice) {
                job(_("Creating text…"), [=] {
                    auto part = lettering(word, h, d);
                    return [this, part] { add({part}); };
                });
                return;
            }
            mesh_job([=](Parts parts) {
                auto  letter        = lettering(word, h, d + .05f);
                auto& p             = parts.front();
                letter.position     = p.position;
                letter.position.z() = p.bounds().max().z() - (choice == 1 ? .05f : d);
                return Parts{combine({p, letter}, choice == 1 ? Boolean::Union : Boolean::Subtract)};
            });
        });
    });
    action("resize", nullptr, [this] {
        auto& pl   = project().plate();
        Vec   size = pl.parts.at(pl.selected).bounds().sizes();
        Form  f(_("Resize or Mirror"), 500);
        f.group(_("Target dimensions"),
                _("Dimensions follow the current orientation. Applying will bake rotation and scale into the mesh."));
        auto x      = f.number(_("Width X (mm)"), .001, 10000, .001, size.x());
        auto y      = f.number(_("Depth Y (mm)"), .001, 10000, .001, size.y());
        auto z      = f.number(_("Height Z (mm)"), .001, 10000, .001, size.z());
        auto mirror = f.choice(_("Mirror"), {_("None"), "X", "Y", "Z"});
        auto units  = f.choice(_("Convert units"), {_("Keep millimetres"), _("Inches to millimetres"), _("Metres to millimetres")});
        f.show(window(), _("Apply"), [=] {
            Vec factors = Vec(number(x), number(y), number(z)).cwiseQuotient(size);
            if (index_of(mirror))
                factors[index_of(mirror) - 1] *= -1;
            factors *= index_of(units) == 1 ? 25.4f : index_of(units) == 2 ? 1000.f : 1.f;
            mesh_job([factors](Parts p) { return Parts{resize_model(p.front(), factors)}; });
        });
    });
    action("auto-orient", nullptr, [this] {
        mesh_job([](Parts p) {
            for (auto& part : p)
                part = orient(part);
            return p;
        });
    });
    action("lay-flat", nullptr, [this] {
        surface_tool = [this](int i, int face, Vec) {
            history.project.plate().choose(i);
            mesh_job([face](Parts p) { return Parts{orient(p.front(), face)}; });
        };
        refresh();
    });
    action("measure", nullptr, [this] {
        surface_tool = [this](int, int, Vec point) {
            surface_tool = [this, point](int, int, Vec other) {
                Vec d = (point - other).cwiseAbs();
                info(_("Point Distance"),
                     decimal(d.norm()) + " mm\nX  " + decimal(d.x()) + "   Y  " + decimal(d.y()) + "   Z  " + decimal(d.z()) + " mm");
            };
            refresh();
            toast(_("Choose the second point"));
        };
        refresh();
    });
    action("paint", nullptr, [this] {
        Form f(_("Paint Surface"), 485);
        f.group(_("Region"),
                _("Click or drag on the model. Marks follow whole triangles. Use Refine Painting Mesh first for finer detail."));
        auto mode    = f.choice(_("Tool"), {_("Single triangle"), _("Round brush"), _("Coplanar faces"), _("Horizontal band"),
                                            _("Connected fill"), _("Fill small gaps")});
        auto radius  = f.number(_("Radius or half-height (mm)"), .1, 100, .1, 5);
        auto visible = [=] {
            auto m = index_of(mode);
            gtk_widget_set_visible(radius, m == 1 || m == 3 || m == 5);
        };
        changed(mode, "selected", visible);
        visible();
        std::vector<std::string> labels = {_("Erase all marks"), _("Enforce supports"), _("Block supports"),  _("Place seam"),
                                           _("Avoid seam"),      _("Add fuzzy skin"),   _("Block fuzzy skin")};
        if (profiles->supports_slots(project()))
            for (int i = 1; i <= 8; i++)
                labels.push_back(std::string(_("Filament slot ")) + std::to_string(i));
        auto type = f.choice(_("Mark"), labels, 1);
        f.show(window(), _("Start Painting"), [=] {
            surface_tool = {};
            view.stroke = [this, m = index_of(mode), a = index_of(type), r = number(radius)](int i, const std::vector<BrushPoint>& points) {
                if (busy || project().plate().locked || points.empty())
                    return;
                auto apply = [this, p = project(), i, m, a, r, points]() mutable {
                    p.plate().choose(i);
                    paint_surface(*p.plate().selection(), points, m, a, r);
                    return [this, p = std::move(p), i]() mutable {
                        if (project().plate().parts.at(i).facets == p.plate().parts.at(i).facets)
                            return;
                        auto brush = view.stroke;
                        edit(std::move(p));
                        view.stroke = std::move(brush);
                        refresh();
                    };
                };
                if (m >= 4 || project().plate().parts.at(i).mesh->size() * points.size() > 150000)
                    job(_("Painting surface…"), std::move(apply));
                else
                    apply()();
            };
            refresh();
        });
    });
    action("ear", nullptr, [this] {
        surface_tool = [this](int i, int, Vec point) {
            auto p = project();
            p.plate().choose(i);
            float first = std::stof(profiles->value(p, "initial_layer_print_height"));
            history.project.plate().choose(i);
            mesh_job([point, first](Parts parts) {
                auto ear      = primitive(Shape::Cylinder, 12, first);
                ear.printable = parts[0].printable;
                ear.place(point.x(), point.y());
                auto& part = parts[0];
                if (!part.volumes.empty())
                    throw std::runtime_error(_("Separate the assembly before adding an ear."));
                auto result                = assemble({part, ear});
                result.volumes.back().name = _("Adhesion ear");
                result.volumes.back().slot = 0;
                return Parts{result};
            });
        };
        refresh();
    });
    action("refine", nullptr, [this] {
        auto&                    pl        = project().plate();
        auto                     triangles = pl.parts.at(pl.selected).mesh->size() / 3;
        std::vector<std::string> counts;
        for (int i = 1; i <= 6 && triangles <= 125000; ++i) {
            triangles *= 4;
            counts.push_back(std::to_string(triangles) + " " + _("triangles"));
        }
        if (counts.empty()) {
            info(_("Refine Painting Mesh"), _("This model is already too detailed for another subdivision. Use Simplify first."));
            return;
        }
        Form f(_("Refine Painting Mesh"), 335);
        f.group(_("Painting detail"), _("Split each triangle into four smaller faces per step. The surface and existing marks stay in "
                                        "place. More faces increase memory use and project size."));
        auto count = f.choice(_("New triangle count"), counts);
        f.show(window(), _("Refine"),
               [=] { mesh_job([steps = index_of(count) + 1](Parts p) { return Parts{refine_mesh(p.front(), steps)}; }); });
    });
    action("clean", nullptr, [this] {
        auto part = project().plate().parts.at(project().plate().selected);
        job(_("Checking triangles…"), [this, part] {
            auto clean     = clean_mesh(part);
            auto count     = (part.mesh->size() - clean.mesh->size()) / 3;
            auto remaining = analyze(clean);
            return [this, clean = std::move(clean), count, remaining] {
                if (!count) {
                    toast(_("No duplicate or degenerate triangles found"));
                    return;
                }
                Form f(_("Clean Mesh"), 410);
                f.group(clean.name, _("Review the result before applying. Duplicate faces keep the first face’s paint. Open edges may "
                                      "still require repair in a CAD editor."));
                f.detail(_("Triangles to remove"), std::to_string(count));
                f.detail(_("Remaining open edges"), std::to_string(remaining.open_edges));
                f.detail(_("Remaining non-manifold edges"), std::to_string(remaining.nonmanifold));
                f.show(window(), _("Clean"), [this, clean] {
                    auto p                 = project();
                    *p.plate().selection() = clean;
                    edit(std::move(p));
                });
            };
        });
    });
    action("details", nullptr, [this] {
        auto& pl   = project().plate();
        auto  part = pl.parts.at(pl.selected);
        job(_("Checking mesh…"), [this, part] {
            auto report = analyze(part);
            return [this, report, part] {
                Form f(_("Model Details"), 535);
                f.group(part.name);
                f.detail(_("Triangles"), std::to_string(part.mesh->size() / 3));
                f.detail(_("Open edges"), std::to_string(report.open_edges));
                f.detail(_("Non-manifold edges"), std::to_string(report.nonmanifold));
                f.detail(_("Degenerate triangles"), std::to_string(report.degenerate));
                f.detail(_("Surface area"), decimal(report.area) + " mm²");
                f.detail(_("Enclosed volume"), decimal(report.volume / 1000) + " cm³");
                f.show(window());
            };
        });
    });
    action("simplify", nullptr, [this] {
        Form f(_("Simplify Mesh"), 300);
        f.group(_("Detail"), _("A larger tolerance removes more detail."));
        auto tolerance = f.number(_("Tolerance (mm)"), .001, 10, .001, .1);
        f.show(window(), _("Simplify"),
               [this, tolerance] { mesh_job([v = number(tolerance)](Parts p) { return Parts{simplify(p.front(), v)}; }); });
    });
    action("split", nullptr, [this] { mesh_job([](Parts p) { return split_shells(p.front()); }, true); });
    action("assemble", nullptr, [this] {
        Form  f(_("Assemble Models"), 410);
        auto& pl = project().plate();
        f.group(pl.parts[pl.selected].name, _("Use the selected model as the base. Parts keep their own colors and settings. Edit Parts "
                                              "and Modifiers lets you adjust each one later."));
        auto align = f.choice(_("Placement"),
                              {_("Keep positions"), _("Center on base"), _("Stack on top"), _("Align left faces"), _("Align front faces")});
        auto role = f.choice(_("Other models"), {_("Printable parts"), _("Negative parts"), _("Settings modifiers"), _("Support enforcers"),
                                                 _("Support blockers")});
        auto density = f.number(_("Modifier infill (%)"), 0, 100, 1, 80);
        auto update  = [=] { gtk_widget_set_visible(density, index_of(role) == 2); };
        changed(role, "selected", update);
        update();
        f.show(window(), _("Assemble"), [=] {
            mesh_job([placement = index_of(align), role = Role(index_of(role)), infill = decimal(number(density))](Parts parts) {
                auto  base = parts[0].bounds();
                float top  = base.max().z();
                for (size_t i = 1; i < parts.size(); ++i) {
                    auto& part = parts[i];
                    if (placement)
                        part.position = parts[0].position;
                    if (placement == 2) {
                        part.position.z() = top;
                        top               = part.bounds().max().z();
                    }
                    if (placement >= 3) {
                        int axis = placement - 3;
                        part.position[axis] += base.min()[axis] - part.bounds().min()[axis];
                    }
                }
                auto out = assemble(parts);
                for (size_t i = 1; i < out.volumes.size(); ++i) {
                    auto& v = out.volumes[i];
                    v.role  = role;
                    if (role != Role::Solid) {
                        v.slot = 0;
                        v.overrides.clear();
                    }
                    if (role == Role::Modifier)
                        v.overrides["sparse_infill_density"] = infill;
                }
                return Parts{out};
            });
        });
    });
    action("separate", nullptr, [this] { mesh_job([](Parts p) { return separate(p.at(0)); }, true); });
    action("parts", nullptr, [this] {
        auto& pl    = project().plate();
        auto& model = pl.parts.at(pl.selected);
        Form  f(_("Edit Parts and Modifiers"), 650);
        f.group(model.name, _("Edit one part at a time. Offsets move it along the plate axes. The assembly rests on the bed."));
        std::vector<std::string> names;
        for (auto& v : model.volumes)
            names.push_back(std::to_string(names.size() + 1) + " · " + v.name);
        auto which   = f.choice(_("Part"), names);
        auto name    = f.text(_("Name"), "");
        auto role    = f.choice(_("Role"), {_("Printable part"), _("Negative part"), _("Settings modifier"), _("Support enforcer"),
                                            _("Support blocker")});
        auto slot    = f.choice(_("Filament slot"), {_("Use model slot"), "1", "2", "3", "4", "5", "6", "7", "8"});
        auto local   = f.toggle(_("Override infill"), false);
        auto density = f.number(_("Infill (%)"), 0, 100, 1, 80);
        f.group(_("Move by"));
        auto x          = f.number(_("X (mm)"), -1000, 1000, .01, 0);
        auto y          = f.number(_("Y (mm)"), -1000, 1000, .01, 0);
        auto z          = f.number(_("Z (mm)"), -1000, 1000, .01, 0);
        auto visibility = [=] {
            auto type = Role(index_of(role));
            gtk_widget_set_visible(slot, type == Role::Solid && profiles->supports_slots(project()));
            gtk_widget_set_visible(local, type == Role::Solid);
            gtk_widget_set_visible(density, type == Role::Modifier || (type == Role::Solid && active(local)));
        };
        auto update = [=, volumes = model.volumes] {
            auto& v = volumes.at(index_of(which));
            gtk_editable_set_text(GTK_EDITABLE(name), v.name.c_str());
            adw_combo_row_set_selected(ADW_COMBO_ROW(role), unsigned(v.role));
            adw_combo_row_set_selected(ADW_COMBO_ROW(slot), v.slot);
            auto it = v.overrides.find("sparse_infill_density");
            adw_switch_row_set_active(ADW_SWITCH_ROW(local), it != v.overrides.end());
            adw_spin_row_set_value(ADW_SPIN_ROW(density), it != v.overrides.end() ? std::stod(it->second) : 80);
            for (auto w : {x, y, z})
                adw_spin_row_set_value(ADW_SPIN_ROW(w), 0);
            visibility();
        };
        changed(which, "selected", update);
        changed(role, "selected", visibility);
        changed(local, "active", visibility);
        update();
        f.show(window(), _("Apply"), [=] {
            auto  p     = project();
            auto& model = *p.plate().selection();
            auto& v     = model.volumes.at(index_of(which));
            v.name      = content(name);
            v.role      = Role(index_of(role));
            v.slot      = v.role == Role::Solid ? index_of(slot) : 0;
            if (v.name.empty())
                throw std::runtime_error(_("Enter a part name."));
            if (v.role != Role::Solid && v.role != Role::Modifier)
                v.overrides.clear();
            else if (v.role == Role::Modifier || active(local))
                v.overrides["sparse_infill_density"] = decimal(number(density));
            else
                v.overrides.erase("sparse_infill_density");
            Vec offset(number(x), number(y), number(z));
            if (!offset.isZero())
                translate_volume(model, index_of(which), offset);
            model.check_volumes();
            edit(std::move(p));
        });
    });
    action("combine", nullptr, [this] {
        auto& pl = project().plate();
        Form  f(_("Combine Models"), 360);
        f.group(
            pl.parts[pl.selected].name,
            _("Subtraction removes the other selected models from the one named above. Solids must overlap for a cut or intersection."));
        auto op    = f.choice(_("Operation"), {_("Merge as one mesh"), _("Union"), _("Subtract"), _("Intersect")});
        auto align = f.toggle(_("Center models together"), false);
        f.show(window(), _("Combine"), [=] {
            mesh_job([v = index_of(op), center = active(align)](Parts parts) {
                if (center)
                    for (auto& part : parts)
                        part.position = parts[0].position;
                return Parts{v ? combine(parts, Boolean(v - 1)) : merged_mesh(parts)};
            });
        });
    });
    action("plane-cut", nullptr, [this] {
        auto& pl   = project().plate();
        Vec   size = pl.parts.at(pl.selected).bounds().sizes();
        Form  f(_("Cut Model"), 460);
        f.group(_("Cut plane"), _("Measure from the minimum coordinate. A horizontal cut can include one centered pin and socket."));
        auto axis   = f.choice(_("Axis"), {"X", "Y", "Z"}, 2);
        auto offset = f.number(_("Distance (mm)"), .01, 10000, .01, size.z() / 2);
        changed(axis, "selected", [=] { adw_spin_row_set_value(ADW_SPIN_ROW(offset), size[index_of(axis)] / 2); });
        auto pin = f.number(_("Pin diameter (mm, 0 to omit)"), 0, 50, .1, 0);
        changed(axis, "selected", [=] { gtk_widget_set_sensitive(pin, index_of(axis) == 2); });
        auto keep = f.choice(_("Keep"), {_("Both halves"), _("Lower half"), _("Upper half")});
        f.show(window(), _("Cut"), [=] {
            mesh_job(
                [a = index_of(axis), o = number(offset), d = number(pin), k = index_of(keep)](Parts p) {
                    auto halves = cut(p.front(), a, o, a == 2 ? d : 0);
                    return k ? Parts{halves.at(k - 1)} : halves;
                },
                true);
        });
    });
    action("variable-layers", nullptr, [this] {
        auto& pl      = project().plate();
        auto& part    = pl.parts.at(pl.selected);
        auto& printer = profiles->machine(project());
        Form  f(_("Variable Layer Height"), 540);
        f.group(part.name,
                _("Adaptive layers use finer steps on sloping surfaces. A manual curve interpolates between the bottom, middle and top."));
        auto type   = f.choice(_("Profile"), {_("Adaptive"), _("Manual curve"), _("Use constant height")});
        auto fine   = f.number(_("Finest layer (mm)"), printer.minimum, printer.maximum, .01, printer.minimum);
        auto coarse = f.number(_("Thickest layer (mm)"), printer.minimum, printer.maximum, .01, printer.maximum);
        auto smooth = f.number(_("Smoothing passes"), 0, 10, 1, 3);
        auto manual = [&](auto label, double pos) {
            auto& curve   = part.curve;
            auto  current = curve.empty() ? std::stod(profiles->value(project(), "layer_height")) :
                                            curve.at((curve.size() - 1) * pos).second;
            return f.number(label, printer.minimum, printer.maximum, .01, current);
        };
        auto bottom = manual(_("Bottom (mm)"), 0.), middle = manual(_("Middle (mm)"), .5), top = manual(_("Top (mm)"), 1.);
        auto update = [=] {
            for (auto w : {fine, coarse, smooth})
                gtk_widget_set_visible(w, index_of(type) == 0);
            for (auto w : {bottom, middle, top})
                gtk_widget_set_visible(w, index_of(type) == 1);
        };
        changed(type, "selected", update);
        update();
        if (!part.curve.empty())
            f.detail(_("Current curve"), std::to_string(part.curve.size()) + _(" control points"));
        f.show(window(), _("Apply"), [=] {
            auto mode = index_of(type);
            mesh_job([mode, low = number(fine), high = number(coarse), passes = number(smooth), a = number(bottom), b = number(middle),
                      c = number(top)](Parts parts) {
                auto& p = parts.front();
                if (mode == 0)
                    p.curve = adaptive_layers(p, low, high, passes);
                else if (mode == 1)
                    p.curve = {{0, a}, {.5, b}, {1, c}};
                else
                    p.curve.clear();
                return parts;
            });
        });
    });
    action("compare-models", nullptr, [this] {
        Form f(_("Compare Model Settings"), 565);
        f.group(_("Settings on this plate"), _("Change values independently. Use the reset button to inherit the plate or project value. "
                                               "Apply saves all changes together."));
        std::vector<Field>       options;
        std::vector<std::string> labels;
        for (auto& field : profiles->fields(project())) {
            if (!Profiles::object_field(field.key) || field.boolean() || !field.options.empty())
                continue;
            options.push_back(field);
            labels.push_back(_(field.label.c_str()));
        }
        auto which   = f.choice(_("Setting"), labels);
        auto draft   = std::make_shared<Project>(project());
        auto syncing = std::make_shared<bool>(false);
        f.group(draft->plate().name);
        std::vector<Action> updates;
        for (size_t i = 0; i < draft->plate().parts.size(); ++i) {
            auto& part = draft->plate().parts[i];
            auto  spin = f.number(std::to_string(i + 1) + " · " + part.name, 0, 600, .01, 0);
            auto  undo = gtk_button_new_from_icon_name("edit-undo-symbolic");
            gtk_widget_set_tooltip_text(undo, _("Use inherited value"));
            gtk_widget_set_valign(undo, GTK_ALIGN_CENTER);
            gtk_widget_add_css_class(undo, "flat");
            adw_action_row_add_suffix(ADW_ACTION_ROW(spin), undo);
            auto update = [=] {
                *syncing        = true;
                auto& field     = options.at(index_of(which));
                auto& plate     = draft->plate();
                auto& edits     = plate.parts[i].overrides;
                auto  inherited = plate.overrides.count(field.key) ? plate.overrides.at(field.key) : profiles->value(*draft, field.key);
                auto  value     = edits.count(field.key) ? edits.at(field.key) : inherited;
                auto  control   = ADW_SPIN_ROW(spin);
                gtk_adjustment_configure(adw_spin_row_get_adjustment(control), std::stod(value), field.minimum, field.maximum, field.step,
                                         field.step * 10, 0);
                adw_spin_row_set_digits(control, field.step < 1 ? 2 : 0);
                adw_action_row_set_subtitle(ADW_ACTION_ROW(spin), edits.count(field.key) ? _("Model override") : _("Inherited"));
                gtk_widget_set_sensitive(undo, edits.count(field.key));
                *syncing = false;
            };
            changed(spin, "value", [=] {
                if (*syncing)
                    return;
                auto& field                                  = options.at(index_of(which));
                draft->plate().parts[i].overrides[field.key] = decimal(adw_spin_row_get_value(ADW_SPIN_ROW(spin)));
                adw_action_row_set_subtitle(ADW_ACTION_ROW(spin), _("Model override"));
                gtk_widget_set_sensitive(undo, true);
            });
            clicked(undo, [=] {
                draft->plate().parts[i].overrides.erase(options.at(index_of(which)).key);
                update();
            });
            updates.push_back(update);
            update();
        }
        changed(which, "selected", [updates] {
            for (auto& update : updates)
                update();
        });
        f.show(window(), _("Apply"), [this, draft] {
            profiles->validate(*draft);
            if (!draft->same_slice(project(), draft->active))
                edit(*draft);
        });
    });
    action("object-options", nullptr, [this] {
        auto& pl   = project().plate();
        auto& part = pl.parts.at(pl.selected);
        Form  f(_("Local Print Settings"), 580);
        f.group(part.name, _("Overrides apply to all selected models. A height range is measured from the plate."));
        GtkWidget* flush = nullptr;
        if (profiles->supports_slots(project())) {
            flush = f.choice(_("Purge into selected models"), {_("Use print setup"), _("Off"), _("On")},
                             part.overrides.count("flush_into_objects") ? (part.overrides.at("flush_into_objects") == "1" ? 2 : 1) : 0);
        }
        auto                     scope = f.choice(_("Apply to"),
                                                  {_("Whole model"), _("New height range"), _("Clear height ranges"), _("Clear model overrides")});
        std::vector<Field>       supported;
        std::vector<std::string> names;
        for (auto& option : profiles->fields(project())) {
            auto& k = option.key;
            if (k == "layer_height" || k == "wall_loops" || k == "sparse_infill_density" || k == "outer_wall_speed" ||
                k == "inner_wall_speed" || k == "top_shell_layers" || k == "bottom_shell_layers") {
                supported.push_back(option);
                names.push_back(_(option.label.c_str()));
            }
        }
        auto which  = f.choice(_("Setting"), names);
        auto value  = f.number(_("Value"), 0, 600, .01, 0);
        auto update = [=] {
            auto& field   = supported.at(index_of(which));
            auto  initial = part.overrides.count(field.key) ? part.overrides.at(field.key) : profiles->value(project(), field.key);
            adw_spin_row_set_value(ADW_SPIN_ROW(value), std::stod(initial));
        };
        changed(which, "selected", update);
        update();
        auto low        = f.number(_("From (mm)"), 0, 1000, .01, 0);
        auto high       = f.number(_("To (mm)"), 0, 1000, .01, part.bounds().max().z());
        auto visibility = [=] {
            gtk_widget_set_visible(low, index_of(scope) == 1);
            gtk_widget_set_visible(high, index_of(scope) == 1);
            gtk_widget_set_visible(which, index_of(scope) < 2);
            gtk_widget_set_visible(value, index_of(scope) < 2);
        };
        changed(scope, "selected", visibility);
        visibility();
        if (!part.overrides.empty() || !part.ranges.empty()) {
            f.group(_("Existing overrides"));
            for (auto& [key, v] : part.overrides)
                f.detail(key, v);
            for (auto& r : part.ranges)
                for (auto& [key, v] : r.settings)
                    f.detail(decimal(r.low) + "–" + decimal(r.high) + " mm", key + " · " + v);
        }
        f.show(window(), _("Apply"), [=] {
            auto  p     = project();
            auto& pl    = p.plate();
            auto& field = supported.at(index_of(which));
            auto  v     = decimal(number(value));
            if (index_of(scope) < 2 && !field.accepts(v))
                throw std::runtime_error(_("Choose a value between ") + decimal(field.minimum) + " – " + decimal(field.maximum));
            for (size_t i = 0; i < pl.parts.size(); ++i)
                if (pl.includes(i)) {
                    auto& part = pl.parts[i];
                    if (flush && index_of(scope) == 0) {
                        if (index_of(flush))
                            part.overrides["flush_into_objects"] = index_of(flush) == 2 ? "1" : "0";
                        else
                            part.overrides.erase("flush_into_objects");
                    }
                    switch (index_of(scope)) {
                    case 0: part.overrides[field.key] = v; break;
                    case 1: {
                        HeightRange range{float(number(low)), float(number(high)), {{field.key, v}}};
                        auto        it = std::find_if(part.ranges.begin(), part.ranges.end(),
                                                      [&](auto& r) { return r.low == range.low && r.high == range.high; });
                        if (it == part.ranges.end())
                            part.ranges.push_back(range);
                        else
                            it->settings[field.key] = v;
                        std::sort(part.ranges.begin(), part.ranges.end(), [](auto& a, auto& b) { return a.low < b.low; });
                        break;
                    }
                    case 2: part.ranges.clear(); break;
                    case 3: part.overrides.clear(); break;
                    }
                }
            profiles->validate(p);
            edit(std::move(p));
        });
    });
    action("front", nullptr, [this] { view.direction(0, M_PI_2); });
    action("back", nullptr, [this] { view.direction(M_PI, M_PI_2); });
    action("left", nullptr, [this] { view.direction(M_PI_2, M_PI_2); });
    action("right", nullptr, [this] { view.direction(-M_PI_2, M_PI_2); });
    action("bottom-view", nullptr, [this] { view.direction(0, M_PI); });
    action("perspective", nullptr, [this] {
        view.perspective = !view.perspective;
        view.redraw();
    });
}

void Window::sync_editor(bool preview)
{
    auto& pl       = project().plate();
    bool  selected = pl.selected >= 0, editable = !busy && !pl.locked;
    bool  single = editable && selected && pl.additional.empty();
    for (auto key : {"shape", "lettering", "sample"})
        enable(key, editable);
    for (auto key : {"delete", "duplicate", "rotate", "center", "cut-selection", "auto-orient", "object-options"})
        enable(key, editable && selected);
    for (auto key : {"variable-layers", "resize", "split", "simplify", "plane-cut", "replace", "copies"})
        enable(key, single);
    for (auto key : {"organize", "select-all", "measure", "stl-all"})
        enable(key, !busy && !pl.parts.empty());
    for (auto key : {"packing", "arrange", "lay-flat", "ear", "paint", "plate-options"})
        enable(key, editable && !pl.parts.empty());
    for (auto key : {"details", "copy", "stl-selected", "stl-separate"})
        enable(key, !busy && selected);
    bool assembly = single && !pl.parts[pl.selected].volumes.empty();
    bool multiple = editable && !pl.additional.empty();
    for (size_t i = 0; i < pl.parts.size(); ++i)
        if (pl.includes(i) && !pl.parts[i].volumes.empty())
            multiple = false;
    for (auto key : {"combine", "assemble"})
        enable(key, multiple);
    for (auto key : {"parts", "separate"})
        enable(key, assembly);
    for (auto key : {"split", "simplify", "plane-cut", "replace"})
        enable(key, single && !assembly);
    enable("refine", single);
    enable("clean", single && !assembly);
    enable("compare-models", editable && !pl.parts.empty());
    enable("earlier", single && pl.selected > 0);
    enable("reload", single && !pl.parts[pl.selected].source.empty());
    enable("paste", editable && !clipboard.empty());
    enable("lock", !busy);
    enable("first-plate", !busy && project().active != 0);
    enable("remove-plate", editable && project().plates.size() > 1);
    enable("duplicate-plate", !busy && project().plates.size() < 256);
    enable("add-plate", !busy && project().plates.size() < 256);
    enable("slots", !busy && profiles->supports_slots(project()));
    enable("purge", editable && profiles->slot_count(project()) > 1);
    enable("order", editable && profiles->slot_count(project()) > 1);
    enable("slice-all", !busy && std::any_of(project().plates.begin(), project().plates.end(), [](auto& p) { return !p.parts.empty(); }));
    enable("export-all", !busy && !results.empty());
    for (auto key : {"paint", "lay-flat", "ear"})
        enable(key, !preview && editable && !pl.parts.empty());
    enable("measure", !preview && !busy && !pl.parts.empty());
    if (preview)
        surface_tool = {};
    if (surface_tool || pl.locked || preview)
        view.stroke = {};
    view.picking_surface = bool(surface_tool);
    enable("cancel", bool(cancel) || bool(surface_tool) || bool(view.stroke));
    adw_banner_set_button_label(ADW_BANNER(get("notice")), view.stroke || surface_tool ? _("Done") : nullptr);
    for (auto key : {"name", "slot"})
        gtk_widget_set_sensitive(rows.at(key), !pl.locked);
    gtk_widget_set_sensitive(model_tools, !pl.locked);
    gtk_widget_set_cursor_from_name(widget("canvas"), surface_tool || view.stroke ? "crosshair" : nullptr);
    if (view.stroke) {
        adw_banner_set_title(ADW_BANNER(get("notice")), _("Click or drag to paint · Esc to finish"));
        adw_banner_set_revealed(ADW_BANNER(get("notice")), true);
    } else if (surface_tool || pl.locked) {
        adw_banner_set_title(ADW_BANNER(get("notice")), surface_tool ? _("Click a surface to apply the tool · Esc to cancel") :
                                                                       _("Plate locked · Unlock in the plate menu to edit models"));
        adw_banner_set_revealed(ADW_BANNER(get("notice")), true);
    }
}
} // namespace Slic3r::Gnome
