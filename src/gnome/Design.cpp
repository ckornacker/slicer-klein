// SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Forms.hpp"
#include "application/Design.hpp"
#include <algorithm>
#include <cmath>

namespace SlicerKlein::Gnome {
using namespace App;
namespace {
using Parts    = std::vector<Part>;
using Surfaces = std::vector<SurfaceRun>;
using Build    = std::function<Parts(Surfaces&)>;
using Apply    = std::function<void(Parts, bool)>;

// A spin row updates its adjustment on focus loss. Preview the actual input
// while typing, without reformatting the field or moving the caret.
double value(GtkWidget* row)
{
    auto adjustment = adw_spin_row_get_adjustment(ADW_SPIN_ROW(row));
    if (!gtk_widget_is_visible(row))
        return gtk_adjustment_get_value(adjustment);
    auto   text = gtk_editable_get_text(GTK_EDITABLE(row));
    char*  end  = nullptr;
    double v    = g_ascii_strtod(text, &end);
    if (text == end || *end || !std::isfinite(v) || v < gtk_adjustment_get_lower(adjustment) || v > gtk_adjustment_get_upper(adjustment))
        throw std::invalid_argument(std::string(adw_preferences_row_get_title(ADW_PREFERENCES_ROW(row))) + " · " +
                                    decimal(gtk_adjustment_get_lower(adjustment)) + " – " + decimal(gtk_adjustment_get_upper(adjustment)));
    return v;
}
void set_value(GtkWidget* row, double v) { adw_spin_row_set_value(ADW_SPIN_ROW(row), v); }

// The dialog owns the draft. Workers only see immutable input values and return
// to the GTK thread through a weak reference. Keep at most one build running and
// coalesce changes while the user is typing or holding a spin button.
class DesignDialog : public std::enable_shared_from_this<DesignDialog>
{
    struct Task
    {
        std::weak_ptr<DesignDialog> owner;
        unsigned                    version;
        Build                       build;
        Parts                       output;
        Surfaces                    surfaces;
        std::string                 error;
        bool                        lacks_base = false;
    };

    GtkWidget* area    = gtk_gl_area_new();
    GtkWidget* status  = gtk_label_new("");
    GtkWidget* spinner = gtk_spinner_new();
    GtkWidget* apply   = nullptr;
    Viewport*  scene   = new Viewport(GTK_GL_AREA(area));
    Vec        bed;
    bool       running = false, closed = false;
    unsigned   revision = 0;
    guint      timer    = 0;
    Parts      draft;

    void message(const std::string& text, bool error = false)
    {
        gtk_label_set_text(GTK_LABEL(status), text.c_str());
        gtk_widget_remove_css_class(status, "warning");
        if (error)
            gtk_widget_add_css_class(status, "error");
        else
            gtk_widget_remove_css_class(status, "error");
    }

    void display(const Parts& parts, const Surfaces& surfaces = {})
    {
        Plate plate;
        plate.parts  = parts;
        plate.locked = true;
        if (parts.size() > 1 && !positioning)
            plate.arrange(bed, 5);
        // Color only the temporary display copy. The printable mesh keeps its original material.
        if (parts.size() == 1)
            for (auto run : surfaces)
                plate.parts.front().volumes.push_back({"", run.triangles, Role::Solid, run.from_tool ? 4u : 1u});
        for (size_t i = 0; i < parts.size(); ++i) {
            plate.parts[i].slot = 1 + i % 3;
            if (positioning) {
                plate.parts[i].volumes.clear();
                plate.parts[i].facets.clear();
            }
            plate.choose(i, true);
        }
        scene->show(plate, bed, nullptr);
    }

    void finish(Task& task)
    {
        if (closed)
            return;
        running = false;
        if (revision != task.version) {
            if (!timer)
                start();
            return;
        }
        gtk_spinner_stop(GTK_SPINNER(spinner));
        if (!task.error.empty()) {
            message(task.error, true);
            display(create ? Parts{} : original);
            return;
        }
        draft = std::move(task.output);
        display(draft, task.surfaces);
        auto size       = draft.front().bounds().sizes().eval();
        auto mm         = [](float x) { return decimal(std::round(x * 100) / 100); };
        auto dimensions = mm(size.x()) + " × " + mm(size.y()) + " × " + mm(size.z()) + " mm";
        bool overhang   = false;
        if (positioning) {
            dimensions = std::string(_("Bottom Z")) + " " + mm(draft.back().position.z()) + " mm  ·  " + _("Top Z") + " " +
                         mm(draft.back().bounds().max().z()) + " mm";
            auto base = draft.front().bounds(), upper = draft.back().bounds();
            overhang = (upper.min().head<2>().array() < base.min().head<2>().array() - .001f).any() ||
                       (upper.max().head<2>().array() > base.max().head<2>().array() + .001f).any();
            if (overhang)
                dimensions += std::string("\n") + _("Extends past the base. Check whether supports are needed.");
        } else if (draft.size() > 1)
            dimensions = std::to_string(draft.size()) + " " + _("pieces") + " · " + _("First piece") + " " + dimensions;
        bool oversized = std::any_of(draft.begin(), draft.end(),
                                     [this](const Part& p) { return (p.bounds().sizes().array() > bed.array() + .001f).any(); });
        if (oversized)
            dimensions += std::string("\n") + _("Too large for this printer. Resize or cut before slicing.");
        else if (task.lacks_base)
            dimensions += std::string("\n") + _("No flat base. Try Place Face on Bed or check supports before printing.");
        message(dimensions);
        if (oversized || task.lacks_base || overhang)
            gtk_widget_add_css_class(status, "warning");
        gtk_widget_set_sensitive(apply, true);
    }

    void start()
    {
        if (closed || running)
            return;
        if (picking) {
            gtk_spinner_stop(GTK_SPINNER(spinner));
            display(original);
            message(positioning ? _("Click a horizontal top face to place the model there.") :
                                  _("Click a flat face in the preview to place the center."));
            return;
        }
        Build build;
        try {
            build = read();
        } catch (const std::exception& e) {
            gtk_spinner_stop(GTK_SPINNER(spinner));
            message(e.what(), true);
            return;
        }
        running               = true;
        auto work             = new Task{weak_from_this(), revision, std::move(build), {}, {}, {}};
        g_autoptr(GTask) task = g_task_new(
            nullptr, nullptr,
            [](GObject*, GAsyncResult* r, gpointer) {
                auto& data = *static_cast<Task*>(g_task_get_task_data(G_TASK(r)));
                if (auto owner = data.owner.lock())
                    owner->finish(data);
            },
            nullptr);
        g_task_set_task_data(task, work, [](gpointer data) { delete static_cast<Task*>(data); });
        g_task_run_in_thread(task, [](GTask* task, gpointer, gpointer data, GCancellable*) {
            auto& t = *static_cast<Task*>(data);
            try {
                t.output = t.build(t.surfaces);
                if (t.output.empty())
                    throw std::runtime_error(_("No geometry remains."));
                for (auto& part : t.output)
                    if (!has_flat_base(part))
                        t.lacks_base = true;
            } catch (const std::exception& e) {
                t.error = e.what();
            }
            g_task_return_boolean(task, true);
        });
    }

    void update()
    {
        if (closed || !apply)
            return;
        ++revision;
        draft.clear();
        gtk_widget_set_sensitive(apply, false);
        gtk_spinner_start(GTK_SPINNER(spinner));
        message(_("Updating preview…"));
        if (timer)
            g_source_remove(timer);
        timer = g_timeout_add(
            110,
            [](gpointer data) -> gboolean {
                auto self   = static_cast<DesignDialog*>(data);
                self->timer = 0;
                self->start();
                return G_SOURCE_REMOVE;
            },
            this);
    }

public:
    Form                            form;
    Parts                           original;
    bool                            create = false, picking = false, positioning = false;
    GtkWidget*                      pick = gtk_button_new_with_label(_("Pick Face"));
    std::function<Build()>          read;
    std::function<void(BrushPoint)> on_pick;

    DesignDialog(const char* title, Vec bed, Parts parts, const Viewport& view) : bed(bed), form(title, 630), original(std::move(parts))
    {
        auto toolbar = ADW_TOOLBAR_VIEW(adw_dialog_get_child(form.dialog));
        adw_dialog_set_content_width(form.dialog, 900);
        gtk_widget_set_size_request(GTK_WIDGET(form.dialog), 320, 360);
        g_object_ref(form.page);
        auto layout = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        adw_toolbar_view_set_content(toolbar, layout);
        auto preview = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
        gtk_widget_set_hexpand(preview, true);
        gtk_widget_set_vexpand(preview, false);
        gtk_widget_add_css_class(preview, "view");
        gtk_box_append(GTK_BOX(layout), preview);
        gtk_widget_set_size_request(form.page, 410, -1);
        gtk_widget_set_hexpand(form.page, false);
        gtk_widget_set_vexpand(form.page, true);
        gtk_box_append(GTK_BOX(layout), form.page);
        g_object_unref(form.page);
        auto small = adw_breakpoint_new(adw_breakpoint_condition_parse("max-width: 760sp"));
        adw_breakpoint_add_setters(small, G_OBJECT(layout), "orientation", GTK_ORIENTATION_VERTICAL, layout, "homogeneous", true, form.page,
                                   "width-request", -1, nullptr);
        adw_dialog_add_breakpoint(form.dialog, small);
        scene->copy_preferences(view);
        scene->model_only = true;
        scene->colors     = {{1, "#4b98e8"}, {2, "#f69a4a"}, {3, "#41bc97"}, {4, "#1c447c"}};
        scene->show({}, bed, nullptr);
        g_object_set_data_full(G_OBJECT(area), "viewport", scene, [](gpointer data) { delete static_cast<Viewport*>(data); });
        gtk_widget_set_vexpand(area, true);
        gtk_widget_set_hexpand(area, true);
        gtk_widget_set_tooltip_text(area, _("Drag to rotate · Scroll to zoom"));
        gtk_accessible_update_property(GTK_ACCESSIBLE(area), GTK_ACCESSIBLE_PROPERTY_LABEL, _("3D design preview"), -1);
        gtk_box_append(GTK_BOX(preview), area);
        auto line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        gtk_widget_set_halign(line, GTK_ALIGN_CENTER);
        gtk_widget_set_margin_start(line, 12);
        gtk_widget_set_margin_end(line, 12);
        gtk_label_set_justify(GTK_LABEL(status), GTK_JUSTIFY_CENTER);
        gtk_label_set_wrap(GTK_LABEL(status), true);
        gtk_widget_add_css_class(status, "numeric");
        g_object_bind_property(spinner, "spinning", spinner, "visible", G_BINDING_SYNC_CREATE);
        gtk_box_append(GTK_BOX(line), spinner);
        gtk_box_append(GTK_BOX(line), status);
        gtk_box_append(GTK_BOX(preview), line);
        auto controls = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_widget_set_halign(controls, GTK_ALIGN_CENTER);
        gtk_widget_set_margin_bottom(controls, 12);
        gtk_box_append(GTK_BOX(preview), controls);
        gtk_box_append(GTK_BOX(controls), pick);
        gtk_widget_set_visible(pick, false);
        auto group = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_widget_add_css_class(group, "linked");
        gtk_box_append(GTK_BOX(controls), group);
        auto button = [group](const char* icon, const char* label, Action fn) {
            auto b = gtk_button_new_from_icon_name(icon);
            gtk_widget_set_tooltip_text(b, label);
            gtk_box_append(GTK_BOX(group), b);
            clicked(b, std::move(fn));
        };
        button("view-app-grid-symbolic", _("View from Above"), [this] { scene->top(); });
        button("zoom-out-symbolic", _("Zoom Out"), [this] { scene->zoom(.8f); });
        button("zoom-in-symbolic", _("Zoom In"), [this] { scene->zoom(1.25f); });
        button("view-restore-symbolic", _("Reset View"), [this] { reset_view(); });
    }
    ~DesignDialog()
    {
        if (timer)
            g_source_remove(timer);
    }

    void reset_view() { scene->fit(true); }

    void look_at(Side side)
    {
        switch (side) {
        case Side::Top: scene->direction(-.2, .53); break;
        case Side::Front: scene->direction(-.18, 1.3); break;
        case Side::Right: scene->direction(-M_PI_2 + .18, 1.3); break;
        case Side::Back: scene->direction(M_PI + .18, 1.3); break;
        case Side::Left: scene->direction(M_PI_2 + .18, 1.3); break;
        case Side::Bottom: scene->direction(.18, M_PI - .45); break;
        }
    }

    void watch(std::initializer_list<GtkWidget*> rows)
    {
        for (auto row : rows) {
            auto prop = ADW_IS_COMBO_ROW(row) ? "selected" : ADW_IS_SWITCH_ROW(row) ? "active" : "text";
            changed(row, prop, [this] { update(); });
        }
    }

    void choose_face(bool choosing)
    {
        picking                = choosing;
        scene->picking_surface = choosing;
        gtk_button_set_label(GTK_BUTTON(pick), choosing ? _("Cancel") : _("Pick Face"));
        gtk_widget_set_cursor_from_name(area, choosing ? "crosshair" : nullptr);
        update();
    }

    void show(GtkWindow* parent, const char* label, Apply accept)
    {
        scene->select = [weak = weak_from_this()](int, bool, int face, Vec hit) {
            if (auto self = weak.lock(); self && !self->closed && self->picking && self->on_pick && !self->running && !self->timer)
                self->on_pick({face, hit});
        };
        fired(form.dialog, "closed", [self = shared_from_this()] { self->closed = true; });
        form.show(parent, label, [self = shared_from_this(), accept] {
            if (self->draft.empty() || self->closed)
                throw std::runtime_error(_("Wait for the design preview."));
            accept(self->draft, self->create);
        });
        apply = adw_dialog_get_default_widget(form.dialog);
        update();
    }
};

std::function<Placement()> placement(DesignDialog& d, GtkWidget* mode, std::function<std::optional<Relief>()> operation)
{
    auto  plane = std::make_shared<Workplane>();
    auto& f     = d.form;
    f.group(_("Placement"),
            _("Dark blue marks the edited surfaces. Offsets start at the center of the chosen side or at the point you pick."));
    auto group  = GTK_WIDGET(f.section);
    auto side   = f.choice(_("Face"), {_("Top"), _("Front"), _("Right"), _("Back"), _("Left"), _("Bottom")});
    auto faces  = GTK_STRING_LIST(adw_combo_row_get_model(ADW_COMBO_ROW(side)));
    auto picked = std::make_shared<Workplane>();
    auto x      = f.number(_("Horizontal offset (mm)"), -1000, 1000, .1, 0);
    auto y      = f.number(_("Vertical offset (mm)"), -1000, 1000, .1, 0);
    auto angle  = f.number(_("Rotation (°)"), -360, 360, 1, 0);
    auto update = [=, &d] {
        d.create = !operation();
        gtk_widget_set_visible(group, !d.create);
        gtk_widget_set_visible(d.pick, !d.create);
    };
    auto orient = [=, &d] {
        if (index_of(side) == 6)
            *plane = *picked;
        else if (!d.original.empty()) {
            *plane = face_plane(d.original.front(), Side(index_of(side)));
            // A hidden placement face must not steer the camera for a standalone shape.
            if (!d.create)
                d.look_at(Side(index_of(side)));
        }
        set_value(x, 0);
        set_value(y, 0);
        d.choose_face(false);
    };
    changed(mode, "selected", [=, &d] {
        bool was_creating = d.create;
        update();
        if (d.create) {
            adw_combo_row_set_selected(ADW_COMBO_ROW(side), 0);
            d.reset_view();
        } else if (was_creating)
            d.look_at(Side::Top);
        d.choose_face(!d.create && d.picking);
    });
    changed(side, "selected", orient);
    clicked(d.pick, [&d] { d.choose_face(!d.picking); });
    d.on_pick = [=, &d](BrushPoint point) {
        try {
            *picked = picked_plane(d.original.front(), point);
            if (g_list_model_get_n_items(G_LIST_MODEL(faces)) == 6)
                gtk_string_list_append(faces, _("Picked face"));
            if (index_of(side) == 6)
                orient();
            else
                adw_combo_row_set_selected(ADW_COMBO_ROW(side), 6);
        } catch (const std::exception&) {
            d.choose_face(true);
        }
    };
    d.watch({mode, x, y, angle});
    update();
    orient();
    return [=]() -> Placement {
        auto relief = operation();
        if (!relief)
            return {};
        return {*relief, *plane, float(value(x)), float(value(y)), float(value(angle))};
    };
}

bool single_solid(const Parts& parts) { return parts.size() == 1 && parts.front().volumes.empty(); }

void shape_form(DesignDialog& d, bool hole)
{
    auto& f      = d.form;
    bool  attach = single_solid(d.original);
    f.group(_("Shape"), attach ? d.original.front().name : _("Create a solid in millimetres."));
    auto mode      = hole ? f.choice(_("Operation"), {_("Cut all the way through"), _("Cut a pocket")}) :
                            f.choice(_("Operation"), {_("New model"), _("Join to model")});
    auto operation = [=]() -> std::optional<Relief> {
        if (hole)
            return index_of(mode) ? Relief::Recess : Relief::Through;
        if (index_of(mode))
            return Relief::Raise;
        return std::nullopt;
    };
    gtk_widget_set_visible(mode, attach);
    std::vector<std::string> shapes{_("Box"),  _("Rounded block"), _("Cylinder"),  _("Hexagon"), _("Rounded slot"),
                                    _("Cone"), _("Tube"),          _("Open tray"), _("Key tag"), _("Sphere")};
    auto                     type = f.choice(_("Shape"), shapes, hole ? unsigned(Structure::Cylinder) : 0);
    // Through cuts require a constant profile. A pocket can also have a tapered bottom.
    auto available = [=] {
        auto     list  = adw_combo_row_get_model(ADW_COMBO_ROW(type));
        unsigned count = operation() == Relief::Through ? unsigned(Structure::Cone) :
                         operation() == Relief::Recess  ? unsigned(Structure::Tube) :
                                                          shapes.size();
        unsigned old   = g_list_model_get_n_items(list);
        if (index_of(type) >= count)
            adw_combo_row_set_selected(ADW_COMBO_ROW(type), unsigned(Structure::Cylinder));
        if (old > count)
            gtk_string_list_splice(GTK_STRING_LIST(list), count, old - count, nullptr);
        for (unsigned i = old; i < count; ++i)
            gtk_string_list_append(GTK_STRING_LIST(list), shapes[i].c_str());
        adw_combo_row_set_enable_search(ADW_COMBO_ROW(type), count > 8);
    };
    changed(mode, "selected", available);
    available();
    f.group(_("Dimensions"));
    auto w       = f.number(_("Width (mm)"), .1, 1000, .1, hole ? 5 : 20);
    auto l       = f.number(_("Depth (mm)"), .1, 1000, .1, 20);
    auto h       = f.number(_("Height (mm)"), .1, 1000, .1, hole ? 2 : 20);
    auto r       = f.number(_("Corner radius (mm)"), .1, 500, .1, 3);
    auto t       = f.number(_("Wall thickness (mm)"), .1, 500, .1, 2);
    auto bore    = f.number(_("Hole diameter (mm)"), .1, 200, .1, 5);
    auto visible = [=] {
        auto s     = Structure(index_of(type));
        bool round = s == Structure::Cylinder || s == Structure::Tube || s == Structure::Sphere || s == Structure::Cone;
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(w), round                   ? _("Diameter (mm)") :
                                                              s == Structure::Hexagon ? _("Across flats (mm)") :
                                                                                        _("Width (mm)"));
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(h), operation() == Relief::Recess ? _("Cut depth (mm)") : _("Height (mm)"));
        gtk_widget_set_visible(l, !round && s != Structure::Hexagon);
        gtk_widget_set_visible(h, s != Structure::Sphere && operation() != Relief::Through);
        gtk_widget_set_visible(r, s == Structure::RoundBox);
        gtk_widget_set_visible(t, s == Structure::Tube || s == Structure::Tray);
        gtk_widget_set_visible(bore, s == Structure::Tag);
    };
    changed(mode, "selected", visible);
    changed(type, "selected", [=] {
        auto s = Structure(index_of(type));
        if (s == Structure::Tag) {
            set_value(w, KEY_TAG.width);
            set_value(l, KEY_TAG.length);
            set_value(h, KEY_TAG.height);
            set_value(bore, KEY_TAG.hole);
        } else if (s == Structure::Tray || s == Structure::Slot) {
            set_value(w, s == Structure::Slot ? 18 : 60);
            set_value(l, s == Structure::Slot ? 6 : 40);
            set_value(h, s == Structure::Slot ? 4 : 16);
        }
        visible();
    });
    visible();
    auto place = placement(d, mode, operation);
    d.watch({type, w, l, h, r, t, bore});
    d.read = [=, &d]() -> Build {
        Dimensions dims{Structure(index_of(type)), float(value(w)), float(value(l)),   float(value(h)),
                        float(value(r)),           float(value(t)), float(value(bore))};
        return [dims, placement = place(), base = d.create ? Parts{} : d.original](Surfaces& surfaces) {
            auto part = make_structure(dims);
            return Parts{base.empty() ? part : apply_tool(base.front(), part, placement, &surfaces)};
        };
    };
}

void text_form(DesignDialog& d, bool emboss)
{
    auto& f = d.form;
    f.group(_("Lettering"), emboss ? d.original.front().name : _("Each letter stands on the print bed."));
    auto                       word   = f.text(_("Text"), _("Label"));
    auto                       mode   = emboss ? f.choice(_("Operation"), {_("Emboss"), _("Engrave")}) : nullptr;
    auto                       font   = f.choice(_("Style"), {_("Bold"), _("Regular"), _("Serif"), _("Monospace")});
    auto                       height = f.number(_("Letter height (mm)"), 1, 200, .1, 8);
    auto                       depth  = f.number(_("Thickness (mm)"), .1, 50, .1, 1);
    std::function<Placement()> place  = [] { return Placement{}; };
    d.create                          = !emboss;
    if (emboss) {
        auto fit = f.toggle(_("Shrink to fit"), true);
        changed(mode, "selected", [=] {
            adw_preferences_row_set_title(ADW_PREFERENCES_ROW(depth), index_of(mode) ? _("Cut depth (mm)") : _("Thickness (mm)"));
        });
        auto read = placement(d, mode, [=] { return index_of(mode) ? Relief::Recess : Relief::Raise; });
        place     = [=] {
            auto result = read();
            result.fit  = active(fit);
            return result;
        };
        d.watch({fit});
    }
    d.watch({word, font, height, depth});
    d.read = [=, &d]() -> Build {
        auto placement = place();
        return [text = content(word), style = LetterStyle(index_of(font)), h = value(height), depth = value(depth), placement,
                base = d.create ? Parts{} : d.original](Surfaces& surfaces) {
            auto part = lettering(text, h, depth, style);
            return Parts{base.empty() ? part : apply_tool(base.front(), part, placement, &surfaces)};
        };
    };
    adw_dialog_set_focus(f.dialog, word);
    gtk_editable_select_region(GTK_EDITABLE(word), 0, -1);
}

void cut_form(DesignDialog& d)
{
    auto& f    = d.form;
    Vec   size = d.original.front().bounds().sizes();
    f.group(_("Cut into pieces"), _("Each piece will rest on the print bed. The plate will be arranged after cutting."));
    auto method   = f.choice(_("Method"), {_("Single cut"), _("Equal slices")});
    auto axis     = f.choice(_("Direction"), {_("Left to right (X)"), _("Front to back (Y)"), _("Bottom to top (Z)")}, 2);
    auto count    = f.number(_("Number of pieces"), 2, 12, 1, 3);
    auto offset   = f.number(_("Distance from bottom (mm)"), .01, 10000, .01, size.z() / 2);
    auto keep     = f.choice(_("Keep"), {_("Both halves"), _("First half"), _("Second half")});
    auto pin      = f.toggle(_("Add a pin and socket"), false);
    auto diameter = f.number(_("Pin diameter (mm)"), .5, 50, .1, 3);
    auto visible  = [=] {
        bool equal     = index_of(method) == 1;
        bool connector = !equal && index_of(axis) == 2 && index_of(keep) == 0;
        gtk_widget_set_visible(count, equal);
        gtk_widget_set_visible(offset, !equal);
        gtk_widget_set_visible(keep, !equal);
        gtk_widget_set_visible(pin, connector);
        gtk_widget_set_visible(diameter, connector && active(pin));
        const char* labels[] = {_("Distance from left (mm)"), _("Distance from front (mm)"), _("Distance from bottom (mm)")};
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(offset), labels[index_of(axis)]);
    };
    changed(axis, "selected", [=] {
        auto n = size[index_of(axis)];
        adw_spin_row_set_range(ADW_SPIN_ROW(offset), .01, std::max(.01f, n - .01f));
        set_value(offset, n / 2);
        visible();
    });
    changed(method, "selected", visible);
    changed(keep, "selected", visible);
    changed(pin, "active", visible);
    adw_spin_row_set_range(ADW_SPIN_ROW(offset), .01, std::max(.01f, size.z() - .01f));
    visible();
    d.watch({method, axis, count, offset, keep, pin, diameter});
    d.read = [=, &d]() -> Build {
        return
            [base = d.original.front(), axis = index_of(axis), count = index_of(method) ? unsigned(value(count)) : 0,
             offset = value(offset), keep = index_of(keep), diameter = gtk_widget_get_visible(diameter) ? value(diameter) : 0](Surfaces&) {
                if (count)
                    return equal_sections(base, axis, count);
                auto halves = cut(base, axis, offset, diameter);
                return keep ? Parts{halves.at(keep - 1)} : halves;
            };
    };
}

void place_form(DesignDialog& d, const Plate& plate, Vec bed)
{
    d.positioning                   = true;
    auto&                    f      = d.form;
    auto                     source = std::make_shared<const Plate>(plate);
    std::vector<std::string> names;
    std::vector<size_t>      bases;
    for (size_t i = 0; i < plate.parts.size(); ++i)
        if (int(i) != plate.selected && plate.parts[i].printable) {
            names.push_back(std::to_string(i + 1) + " · " + plate.parts[i].name);
            bases.push_back(i);
        }
    f.group(plate.parts[plate.selected].name,
            _("The orange model moves onto the blue base. Both stay separate. Use Pick Face to choose a spot on a flat top surface."));
    auto base    = f.choice(_("Base model"), names);
    auto anchor  = f.choice(_("Position"), {_("Top center")});
    auto options = GTK_STRING_LIST(adw_combo_row_get_model(ADW_COMBO_ROW(anchor)));
    auto hit     = std::make_shared<BrushPoint>();
    f.group(_("Offsets"), _("Move from the chosen point along the bed axes. Check overhangs in Preview."));
    auto x = f.number(_("X (mm)"), -1000, 1000, .1, 0);
    auto y = f.number(_("Y (mm)"), -1000, 1000, .1, 0);
    for (auto row : {x, y})
        adw_spin_row_set_digits(ADW_SPIN_ROW(row), 2);
    auto reset = [=, &d] {
        set_value(x, 0);
        set_value(y, 0);
        d.choose_face(false);
    };
    auto change_base = [=, &d] {
        d.original = {source->parts.at(bases.at(index_of(base)))};
        gtk_widget_set_visible(anchor, false);
        adw_combo_row_set_selected(ADW_COMBO_ROW(anchor), 0);
        if (g_list_model_get_n_items(G_LIST_MODEL(options)) > 1)
            gtk_string_list_remove(options, 1);
        reset();
    };
    changed(base, "selected", change_base);
    changed(anchor, "selected", reset);
    gtk_widget_set_visible(d.pick, true);
    clicked(d.pick, [&d] { d.choose_face(!d.picking); });
    d.on_pick = [=](BrushPoint point) {
        *hit = point;
        if (g_list_model_get_n_items(G_LIST_MODEL(options)) == 1)
            gtk_string_list_append(options, _("Picked face"));
        gtk_widget_set_visible(anchor, true);
        adw_combo_row_set_selected(ADW_COMBO_ROW(anchor), 1);
        reset();
    };
    d.watch({x, y});
    change_base();
    d.read = [=]() -> Build {
        auto  index    = bases.at(index_of(base));
        auto& lower    = source->parts[index];
        Vec   position = face_plane(lower, Side::Top).origin;
        if (index_of(anchor)) {
            if (picked_plane(lower, *hit).normal().z() < .999999f)
                throw std::invalid_argument(_("Pick a horizontal face that points up."));
            position = hit->hit;
        }
        position.x() += value(x);
        position.y() += value(y);
        return [source, index, position, bed](Surfaces&) {
            auto upper     = source->parts[source->selected];
            auto base      = source->parts[index];
            upper.position = position;
            check_contact(base, upper);
            // Validate just this stack so unrelated floating objects can be fixed one at a time.
            auto candidate                  = *source;
            candidate.selection()->position = position;
            for (auto& group : candidate.placement_groups()) {
                if (std::find(group.begin(), group.end(), size_t(candidate.selected)) == group.end())
                    continue;
                Plate stack;
                for (auto i : group)
                    stack.parts.push_back(candidate.parts[i]);
                if (auto issue = stack.issue(bed); !issue.empty())
                    throw std::invalid_argument(issue);
                print_stacks(stack);
                break;
            }
            return Parts{base, upper};
        };
    };
}

void combine_form(DesignDialog& d)
{
    auto& f = d.form;
    f.group(_("Combine models"), _("The base supplies the filament and settings. Use Assemble Models to keep separate materials."));
    std::vector<std::string> names;
    for (auto& part : d.original)
        names.push_back(std::to_string(names.size() + 1) + " · " + part.name);
    auto base     = f.choice(_("Base model"), names);
    auto op       = f.choice(_("Operation"), {_("Join solids"), _("Subtract from base"), _("Keep overlap"), _("Group as one mesh")});
    auto position = f.choice(_("Placement"), {_("Keep positions"), _("Center on base"), _("Stack on top")}, 2);
    f.group(_("Move the other models"), _("Offsets apply after placement, along the print bed axes."));
    auto x = f.number(_("X (mm)"), -1000, 1000, .1, 0);
    auto y = f.number(_("Y (mm)"), -1000, 1000, .1, 0);
    auto z = f.number(_("Z (mm)"), -1000, 1000, .1, 0);
    changed(op, "selected", [=] { adw_combo_row_set_selected(ADW_COMBO_ROW(position), index_of(op) == 3 ? 0 : index_of(op) ? 1 : 2); });
    d.watch({op, base, position, x, y, z});
    d.read = [=, &d]() -> Build {
        return [parts = d.original, index = index_of(base), mode = index_of(op), where = index_of(position),
                delta = Vec(value(x), value(y), value(z))](Surfaces&) mutable {
            std::rotate(parts.begin(), parts.begin() + index, parts.begin() + index + 1);
            auto& first = parts.front();
            float top   = first.bounds().max().z();
            for (size_t i = 1; i < parts.size(); ++i) {
                if (where)
                    parts[i].position = first.position;
                if (where == 2) {
                    parts[i].position.z() = top;
                    top                   = parts[i].bounds().max().z();
                }
                parts[i].position += delta;
            }
            if (mode == 3)
                return Parts{merged_mesh(parts)};
            return Parts{combine(parts, Boolean(mode))};
        };
    };
}
} // namespace

void Window::bind_design()
{
    auto open = [this](const char* title, const char* label, auto setup) {
        auto draft = std::make_shared<DesignDialog>(title, profiles->machine(project()).bed, project().plate().chosen(), view);
        setup(*draft);
        draft->show(window(), label, [this](Parts parts, bool create) {
            if (create) {
                add(std::move(parts));
                view.fit(true);
                return;
            }
            const bool arrange = parts.size() > 1;
            mesh_job([parts = std::move(parts)](Parts) { return parts; }, arrange);
        });
    };
    action("shape", nullptr, [open] { open(_("Add Shape"), _("Apply"), [](auto& d) { shape_form(d, false); }); });
    action("hole", nullptr, [open] { open(_("Hole or Pocket"), _("Apply"), [](auto& d) { shape_form(d, true); }); });
    action("lettering", nullptr, [open] { open(_("Freestanding Text"), _("Apply"), [](auto& d) { text_form(d, false); }); });
    action("emboss", nullptr, [open] { open(_("Emboss or Engrave"), _("Apply"), [](auto& d) { text_form(d, true); }); });
    action("plane-cut", nullptr, [open] { open(_("Cut into Pieces"), _("Split"), cut_form); });
    action("combine", nullptr, [open] { open(_("Combine Models"), _("Combine"), combine_form); });
    action("place-on", nullptr, [this] {
        auto bed   = profiles->machine(project()).bed;
        auto draft = std::make_shared<DesignDialog>(_("Place on Model"), bed, Parts{}, view);
        place_form(*draft, project().plate(), bed);
        draft->show(window(), _("Place"), [this](Parts parts, bool) {
            auto  p        = project();
            auto& position = p.plate().selection()->position;
            if (position != parts.back().position) {
                position = parts.back().position;
                edit(std::move(p));
                view.fit(true);
            }
        });
    });
}
} // namespace SlicerKlein::Gnome
