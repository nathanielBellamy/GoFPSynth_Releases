//------------------------------------------------------------------------------
// gf_generic_editor.h - An editor for any family synth, laid out from its param table: what a
// new member gets until it has its own look (plan: "a new member costs one engine").
//
//   header   name, LCD (patch, part, voices, chord), PATCH < >, PART < >, ARP, KEYS mode, SAVE, LOAD
//   plates   the engine's settings grouped by key prefix ("osc1.", "filter.", ...), in table order,
//            per-part ones following the selected part; globals on a MASTER plate
//   ranger   midi-ranger: the selected part's arp (plays, rhythm, rate, gate, strum, octave, span,
//            swing), its route to the synth, the chord mode / key / scale
//------------------------------------------------------------------------------
#pragma once

#include "gf_editor.h"

namespace gf {

class GenericEditor : public EditorBase
{
public:
    explicit GenericEditor(SynthPlugin* p);
    void build(VSTGUI::CFrame* f) override;
    void tick() override;

    static const draw::Style& defaultStyle(); // neutral grey + amber (until a synth has its look)

private:
    struct Group {
        std::string title;
        std::vector<const gf_param_t*> params;
    };
    std::vector<Group> groups() const;
    int layoutHeight();
    draw::Cache bg;
    std::vector<VSTGUI::CRect> plates;
    std::vector<std::string> titles;
};

} // namespace gf
