#pragma once
#include <QString>
#include <QColor>

// Plain data model for one enclosure design. No Qt Widgets dependency so the
// acoustic math in portphysics.h can be unit-tested against it.
struct BoxModel
{
    QString name;
    bool    autoName = true;  ///< true = name is auto-generated; false = user-chosen
    int     driverId = -1;

    // Editable driver T/S params
    double  fs    = 0.0;
    double  Vas_L = 0.0;
    double  Qts   = 0.0;
    double  Qes   = 0.0;

    // Secondary driver params (locked spinboxes)
    double  Qms    = 0.0;
    double  Re     = 0.0;
    double  mms_g  = 0.0;
    double  BL     = 0.0;
    double  Sd_cm2 = 0.0;

    // Enclosure type
    enum class EncType { Sealed = 0, Vented = 1, IB = 2, Bandpass4 = 3, Bandpass6 = 4,
                         TransmissionLine = 5 };
    EncType encType = EncType::Sealed;

    // Transmission line (pipe): a duct driven by the driver's rear face —
    // quarter-wave resonator, "extended baffle" at low f.
    double  lineLength_cm        = 120.0; ///< Physical duct length [cm]
    int     lineShape            = 0;     ///< 0 = round, 1 = rectangular (internal W×H)
    double  lineDiameter_mm      = 100.0; ///< Round: internal diameter at the rear end [mm]
    double  lineWidth_mm         = 200.0; ///< Rect: internal width [mm]
    double  lineHeight_mm        = 100.0; ///< Rect: internal height [mm]
    double  lineMouthDiameter_mm = 0.0;   ///< Round: exit diameter [mm]; 0 = same as line Ø (straight)
    double  lineMouthWidth_mm    = 0.0;   ///< Rect: exit width [mm]; 0 (either dim) = same as line W×H
    double  lineMouthHeight_mm   = 0.0;   ///< Rect: exit height [mm]
    double  lineStuffing_kgm3    = 0.0;   ///< Stuffing density [kg/m³]; 0 = empty pipe
    double  lineDriverOffset_pct = 0.0;   ///< Driver position from the closed end [% of L]; 0 = at the end
    int     lineClosedEnd        = 0;     ///< 0 = open far end, 1 = rigid closed end
    // Isobaric-TL experiment: one driver at EACH end of a closed duct, rears
    // coupled through the line, both fronts radiating. Modelled explicitly
    // (mounting::withMounting skips the composite transform for this mode).
    int     lineDualDriver       = 0;     ///< 1 = drivers at each end (isobaric TL)
    double  lineDriver2Offset_pct = 0.0;  ///< Driver 2 position, % from ITS end
    int     lineDualFlip         = 0;     ///< 1 = reverse driver 2 polarity (push-pull)

    // For bandpass: volumeL/fb/QL refer to the REAR chamber (sealed for
    // BP4, vented for BP6); the front chamber is volumeFront_L / fbFront /
    // QLFront below.
    //
    // Port geometry follows the Port tab's controls:
    //   BP6 – port* is the rear chamber's port, portFront* the front's;
    //   BP4 – the box has ONE port (on the front chamber) and the tab edits
    //         it through the main port* controls, so port* describes it and
    //         portFront* is unused.
    // Do not read portFront* directly for a bandpass front port — use
    // pp::frontChamberPort (simulation) or portgeo::mainPort / frontPort
    // (length, drawing), which make that choice in one place.
    double  volumeL  = 40.0;
    double  fb       = 35.0;  ///< Port tuning frequency [Hz]  (rear for bandpass)
    double  QL       = 7.0;   ///< Box/port losses Q           (rear for bandpass)

    // Inside dimensions of the box [mm]; 0 = not entered (TSBoss works that
    // one out from the volume). They shape the enclosure drawing and its fit
    // checks ONLY — the acoustics always use the volumes. Sealed, vented and
    // bandpass; for a bandpass they are the whole box (both chambers, depth
    // without the divider). See encgeo::boxFor.
    double  boxWidth_mm  = 0.0;
    double  boxHeight_mm = 0.0;
    double  boxDepth_mm  = 0.0;

    // Damping wool in the box, as weight per volume of air [kg/m³]; 0 = empty.
    // Sealed, vented and bandpass (there: the rear chamber, with the front
    // chamber's below). It makes the chamber act larger and adds a loss — see
    // stuffing.h; read it through pp::chamberOf. A transmission line has its
    // own, lineStuffing_kgm3, and an infinite baffle has no box to stuff.
    double  stuffing_kgm3      = 0.0;
    double  stuffingFront_kgm3 = 0.0;   ///< Bandpass front chamber

    // What the "loudest at one frequency" suggestion is asked for (loudestbox.h).
    // Sizes nothing until that suggestion is used.
    double  loudFreq_Hz     = 30.0;
    double  loudMaxVolume_L = 50.0;

    // Bandpass front chamber
    double  volumeFront_L      = 40.0;
    double  fbFront            = 60.0;
    double  QLFront            = 7.0;
    int     portFrontShape     = 0;
    double  portFrontWidth_mm  = 75.0;
    double  portFrontHeight_mm = 50.0;
    int     portFrontWalls     = 0;
    int     numPortsFront      = 1;
    double  portFrontWallThick_mm   = 3.0;
    double  portFrontInsertDepth_mm = 0.0;
    double  portFrontExtraSurfArea_cm2 = 0.0;
    int     portFrontFlare     = 0;

    // Port geometry (for length calculation only, not the acoustic simulation)
    int     portShape    = 0;     ///< 0 = round, 1 = rectangular
    double  portWidth_mm = 75.0;  ///< Round: inner diameter [mm]; Rect: width [mm]
    double  portHeight_mm= 50.0;  ///< Rectangular port height [mm]
    int     portWalls    = 0;     ///< Rect only — enclosure walls shared: 0–3
    int     numPorts     = 1;     ///< Number of identical parallel ports

    // Round-port extras
    double  portWallThick_mm   = 3.0;  ///< Round port tube wall thickness [mm]
    double  portInsertDepth_mm = 0.0;  ///< How much the port extends into the box [mm]

    // Extra surface area (e.g. bracing obstructing port airflow) [cm²]
    double  portExtraSurfArea_cm2 = 0.0;

    // Velocity sensitivity of the port end correction (acoustic-mass term).
    // 0 = off (v1 default). Wired into portZ() for later validation.
    double  mapVelCoeff = 0.0;

    // Flare
    int     portFlare = 0;  ///< 0=straight, 1=one end flared, 2=both ends flared

    // Driver count — number of driver units in the cabinet. With Isobaric
    // mounting each unit is a compound PAIR (the UI relabels to "# Pairs").
    int     numDrivers   = 1;

    // Isobaric (compound) mounting: two drivers acoustically locked by a
    // coupling chamber act as one composite driver — Vas/2, mms×2, BL and
    // Rₑ ×2 (pair internally series), Pe×2; fs/Q/Sd/Xmax unchanged.
    // Baked into simulation copies by mounting::withMounting().
    enum class Mounting { Normal = 0, Isobaric = 1 };
    Mounting mounting = Mounting::Normal;

    // Multi-driver wiring mode (affects electrical parameter scaling in acoustic sim)
    enum class WiringMode { Series = 0, Parallel = 1, Separate = 2 };
    WiringMode wiringMode = WiringMode::Series;

    // Voice coil type (informational only — from driver record)
    bool    isDVC      = false;
    int     dvcWiring  = 0;  ///< 0=series, 1=parallel

    // Large-signal reference (from driver record, not user-editable)
    double  xmax_mm  = 0.0;  ///< Peak linear excursion [mm] — 0 if unknown
    double  xlim_mm  = 0.0;  ///< Mechanical excursion limit [mm] — 0 if unknown
    double  pe_W     = 0.0;  ///< Rated continuous (RMS) power per driver [W] — 0 if unknown

    // Optional added cone mass (e.g. felt rings, mass-loading test) [g]
    // Shifts fs, Qts, Qes, Qms while leaving Vas/Cms/Re/BL/Sd unchanged.
    double  addedMass_g = 0.0;

    // Subsonic protection filter (Butterworth high-pass before the amp).
    int     hpfOrder = 0;     ///< 0 = off, 2 = 12 dB/oct, 4 = 24 dB/oct
    double  hpfFreq  = 20.0;  ///< −3 dB corner frequency [Hz]

    // Computed results
    double  alpha   = 0.0;
    double  Fc      = 0.0;  ///< Sealed: system resonance; Vented: echoes fb
    double  Qtc     = 0.0;  ///< Sealed only (0 for vented)
    double  f3      = 0.0;
    double  eta     = 0.0;
    double  spl     = 0.0;
    double  portF1H = 0.0;  ///< Ported: first pipe resonance of the port, c / 2L [Hz]
    double  portF2H = 0.0;  ///< Ported: second pipe resonance, c / L [Hz]
    // Bandpass results
    double  f3Low            = 0.0;
    double  f3High           = 0.0;
    double  passbandRippleDb = 0.0;
    double  peakSpl          = 0.0;

    QColor  color;

    /// Plot visibility — toggled by left-clicking the model list.
    /// When false, the model is dimmed in the list and skipped on
    /// every plot.  Selection (active row) is independent of this.
    bool    visible = true;
};
