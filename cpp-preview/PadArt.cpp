#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <map>
#include <tuple>
#include <vector>
#include "PadArt.h"

namespace {

constexpr ShellVariant Variants[] = {
    {L"00", L"Bianco", RGB(227,232,242)},
    {L"01", L"Midnight Black", RGB(52,57,67)},
    {L"02", L"Cosmic Red", RGB(191,40,80)},
    {L"03", L"Nova Pink", RGB(245,74,171)},
    {L"04", L"Galactic Purple", RGB(120,67,230)},
    {L"05", L"Starlight Blue", RGB(83,198,244)},
    {L"06", L"Grey Camouflage", RGB(133,136,137), ShellFinish::Camouflage},
    {L"07", L"Volcanic Red", RGB(185,51,61)},
    {L"08", L"Sterling Silver", RGB(177,183,194)},
    {L"09", L"Cobalt Blue", RGB(56,94,197)},
    {L"10", L"Chroma Teal", RGB(68,169,155)},
    {L"11", L"Chroma Indigo", RGB(84,87,203)},
    {L"12", L"Chroma Pearl", RGB(236,221,233)},
    {L"30", L"30th Anniversary", RGB(161,165,171), ShellFinish::Anniversary},
    {L"Z1", L"God of War Ragnarök", RGB(194,206,233)},
    {L"Z2", L"Spider-Man 2", RGB(160,38,57)},
    {L"Z3", L"Astro Bot", RGB(220,232,255)},
    {L"Z4", L"Fortnite", RGB(97,148,238)},
    {L"Z5", L"Monster Hunter Wilds", RGB(130,44,50)},
    {L"Z6", L"The Last of Us", RGB(51,52,58)},
    {L"Z7", L"Ghost of Yōtei Gold", RGB(212,195,161)},
    {L"ZB", L"Icon Blue", RGB(76,104,207)},
    {L"ZC", L"Astro Bot Joyful Edition", RGB(220,232,255)},
    {L"ZE", L"Genshin Impact", RGB(231,230,222)},
    {L"N1", L"Techno Red", RGB(238,18,52)},
    {L"N2", L"Remix Green", RGB(181,238,51)},
    {L"N3", L"Rhythm Blue", RGB(0,184,237)},
    {L"N4", L"Gran Turismo", RGB(236,236,236)},
    {L"N5", L"LISA", RGB(226,229,252)},
    {L"N6", L"GTA VI Black", RGB(48,41,55)},
    {L"N7", L"GTA VI White", RGB(238,234,250)},
    {L"N8", L"Wolverine Adamantium", RGB(51,51,51)},
    {L"N9", L"Wolverine Battle Yellow", RGB(39,31,34)},
    {L"NA", L"007 First Light", RGB(223,185,102)},
    {L"NB", L"Marathon", RGB(240,240,239)},
    {L"NC", L"Death Stranding 2", RGB(35,35,41)},
    {L"ND", L"God of War 20th Anniversary", RGB(232,233,234)},
    {L"NE", L"Ghost of Yōtei Black", RGB(231,227,222)},
    {L"NF", L"Helldivers 2", RGB(39,39,50)},
    {L"NG", L"Concord", RGB(43,41,42)},
    {L"NH", L"Final Fantasy XVI", RGB(39,37,39)},
    {L"NI", L"Hogwarts Legacy", RGB(37,35,38)},
    {L"NJ", L"LeBron James", RGB(32,33,39)},
    {L"NK", L"Flare Orange", RGB(255,67,35)},
    {L"NL", L"Emerald Green", RGB(0,103,101)},
    {L"NM", L"Graphite Gray", RGB(53,55,71)},
    {L"NN", L"Alpine Green EWC 25", RGB(0,87,85)}
};

COLORREF Mix(COLORREF first, COLORREF second, float amount) {
    auto blend = [amount](int a, int b) { return static_cast<int>(a + (b - a) * amount); };
    return RGB(blend(GetRValue(first), GetRValue(second)), blend(GetGValue(first), GetGValue(second)),
        blend(GetBValue(first), GetBValue(second)));
}

constexpr int ArtworkWidth = 288;
constexpr int ArtworkHeight = 192;

std::vector<Gdiplus::ARGB> CamouflagePattern() {
    using namespace Gdiplus;
    Bitmap pattern(ArtworkWidth, ArtworkHeight, PixelFormat32bppARGB);
    const Color pale(138, 137, 130), shale(78, 89, 89), charcoal(57, 52, 60), stone(109, 108, 105);
    {
        Graphics graphics(&pattern);
        graphics.Clear(Color(95, 100, 97));
        graphics.SetSmoothingMode(SmoothingModeAntiAlias);
        auto patch = [&](const Color& color, std::initializer_list<PointF> contour) {
            SolidBrush brush(color);
            graphics.FillClosedCurve(&brush, contour.begin(), static_cast<INT>(contour.size()), FillModeWinding, .48f);
        };

        // Full-size pattern; the shell and touchpad regions clip it to the modeled surfaces.
        patch(charcoal, {{18,6},{40,3},{54,11},{71,9},{83,20},{67,30},{52,27},{47,38},{29,29},{15,35}});
        patch(shale, {{8,26},{27,29},{31,44},{49,47},{41,64},{27,67},{28,89},{11,97},{-8,83},{1,65}});
        patch(pale, {{43,65},{56,62},{68,70},{84,61},{96,70},{81,88},{72,87},{60,108},{45,103},{37,88}});
        patch(stone, {{-5,102},{13,86},{27,92},{31,104},{45,102},{56,115},{40,128},{20,125},{7,140},{-7,126}});
        patch(charcoal, {{4,116},{15,112},{25,125},{43,130},{44,145},{27,150},{28,171},{12,179},{5,162},{-5,151}});
        patch(pale, {{16,151},{30,147},{45,157},{49,170},{31,181},{26,193},{9,186},{11,173},{-1,164}});
        patch(shale, {{9,173},{18,174},{25,184},{39,181},{43,195},{28,203},{4,199},{-6,186}});

        patch(charcoal, {{81,-7},{106,-3},{124,7},{117,17},{104,20},{92,32},{78,23},{72,8}});
        patch(pale, {{116,-4},{132,-4},{140,6},{127,15},{126,25},{112,33},{118,50},{107,65},{92,62},{91,46},{99,32},{97,21}});
        patch(charcoal, {{128,15},{145,10},{154,21},{148,31},{155,43},{152,53},{164,68},{149,78},{132,68},{123,54},{134,43},{121,30}});
        patch(shale, {{161,2},{187,-4},{200,7},{194,19},{201,31},{192,44},{178,45},{174,57},{158,49},{155,32}});
        patch(pale, {{183,40},{196,32},{209,37},{216,48},{203,55},{197,69},{182,67},{172,59}});

        patch(charcoal, {{207,7},{227,-5},{246,0},{252,12},{270,12},{278,25},{264,34},{249,23},{234,31},{221,23},{204,21}});
        patch(shale, {{251,43},{268,31},{291,37},{292,62},{275,66},{274,86},{259,87},{244,75},{231,68},{237,52}});
        patch(pale, {{204,58},{222,56},{234,71},{249,74},{254,90},{270,98},{253,114},{233,105},{225,94},{210,95},{198,78}});
        patch(charcoal, {{239,99},{255,102},{261,115},{281,112},{292,127},{282,141},{265,136},{257,146},{240,139},{224,122}});
        patch(stone, {{260,131},{273,128},{290,138},{293,155},{280,162},{269,157},{256,174},{245,166},{248,149}});
        patch(shale, {{260,167},{276,155},{289,163},{293,178},{281,197},{261,198},{250,183}});
        patch(charcoal, {{272,174},{280,166},{293,172},{296,194},{281,203},{269,200},{261,185}});
    }
    const Rect bounds(0, 0, ArtworkWidth, ArtworkHeight);
    BitmapData data{};
    if (pattern.LockBits(&bounds, ImageLockModeRead, PixelFormat32bppARGB, &data) != Ok) return {};
    std::vector<ARGB> pixels(ArtworkWidth * ArtworkHeight);
    for (int y = 0; y < ArtworkHeight; ++y) {
        const auto row = static_cast<const BYTE*>(data.Scan0) + static_cast<std::ptrdiff_t>(y) * data.Stride;
        std::memcpy(pixels.data() + y * ArtworkWidth, row, ArtworkWidth * sizeof(ARGB));
    }
    pattern.UnlockBits(&data);
    return pixels;
}

// Coordinates of the front view in each original product photograph.
Gdiplus::RectF FrontView(const std::wstring& id) {
    if (id == L"N1" || id == L"N2" || id == L"N3") return {295,133,610,405};
    if (id == L"N8" || id == L"N9") return {134,141,932,618};
    if (id == L"N4" || id == L"N5" || id == L"N6" || id == L"N7" ||
        id == L"NA" || id == L"NB") return {146,34,908,602};
    if (id == L"NC" || id == L"NF") return {714,476,2172,1440};
    if (id == L"ND") return {317,212,966,640};
    if (id == L"NE") return {190,127,580,384};
    if (id == L"NG") return {52,157,664,440};
    if (id == L"NH") return {108,448,1848,1225};
    if (id == L"NI") return {381,153,1158,768};
    if (id == L"NJ") return {0,0,720,478};
    if (id == L"NK" || id == L"NL" || id == L"NM") return {508,338,1544,1024};
    if (id == L"NN") return {2,467,1396,911};
    if (id == L"00") return {95,63,290,192};
    if (id == L"01" || id == L"02") return {116,53,246,162};
    if (id == L"03" || id == L"05") return {117,53,246,162};
    if (id == L"06") return {56,11,368,244};
    if (id == L"30" || id == L"Z2") return {508,338,1544,1024};
    if (id == L"E00") return {85,35,304,202};
    if (id == L"E30") return {0,0,1240,820};
    if (id == L"E01" || id == L"ZE" || id == L"ZB") return {714,476,2172,1440};
    if (id == L"Z1") return {22,95,436,289};
    if (id == L"Z3") return {2,0,1996,1320};
    if (id == L"Z4") return {9,13,770,510};
    if (id == L"Z5") return {85,32,310,205};
    if (id == L"Z6") return {18,91,441,293};
    if (id == L"Z7") return {116,85,248,164};
    if (id == L"ZC") return {4,0,2165,1435};
    return {118,53,244,162};
}

// Front silhouette in the normalized 310 x 205 view.
void AddSilhouette(Gdiplus::GraphicsPath& outline, bool edge) {
    outline.AddBezier(3,165,0,122,10,66,34,17);
    outline.AddLine(34,17,40,15);
    outline.AddBezier(40,15,39,9,65,1,78,2);
    outline.AddLine(78,2,79,8);
    outline.AddBezier(79,8,121,3,189,3,231,8);
    outline.AddLine(231,8,232,2);
    outline.AddBezier(232,2,245,1,271,9,270,15);
    outline.AddLine(270,15,276,17);
    outline.AddBezier(276,17,300,66,310,122,307,165);
    outline.AddBezier(307,165,305,194,294,202,269,203);
    if (edge) outline.AddBezier(269,203,246,158,248,135,218,132);
    else outline.AddBezier(269,203,248,162,251,134,218,132);
    outline.AddLine(218,132,92,132);
    if (edge) outline.AddBezier(92,132,62,135,64,158,41,203);
    else outline.AddBezier(92,132,62,132,62,162,41,203);
    outline.AddBezier(41,203,16,202,5,194,3,165);
    outline.CloseFigure();
}

std::unique_ptr<Gdiplus::Bitmap> ProductView(bool edge, const std::wstring& code) {
    using namespace Gdiplus;
    const auto id = edge ? L"E" + code : code;
    auto resource = FindResourceW(nullptr, (L"PAD_" + id).c_str(), RT_RCDATA);
    if (!resource) return nullptr;
    auto bytes = LockResource(LoadResource(nullptr, resource));
    const auto size = SizeofResource(nullptr, resource);
    IStream* stream = nullptr;
    if (!bytes || FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) return nullptr;
    std::unique_ptr<IStream, void(*)(IStream*)> holder(stream, [](IStream* s){ s->Release(); });
    if (FAILED(stream->Write(bytes, size, nullptr)) || FAILED(stream->Seek({}, STREAM_SEEK_SET, nullptr))) return nullptr;
    Bitmap source(stream);
    if (source.GetLastStatus() != Ok) return nullptr;
    auto crop = FrontView(id);
    // The high-resolution catalog shots retain the original 480 px framing.
    if (source.GetWidth() == 1200 && !id.starts_with(L"N")) {
        crop.X *= 2.5f;
        crop.Y *= 2.5f;
        crop.Width *= 2.5f;
        crop.Height *= 2.5f;
    }
    auto result = std::make_unique<Bitmap>(620, 410, PixelFormat32bppPARGB);
    Graphics g(result.get());
    g.Clear(Color(0,0,0,0));
    g.ScaleTransform(2,2);
    // Shared silhouette excludes studio backdrops and the floor shadow.
    GraphicsPath outline;
    AddSilhouette(outline, edge);
    if (id != L"E30") g.SetClip(&outline);
    if (edge && id != L"E30") {
        for (int x : {97,195}) g.SetClip(Rect(x,130,18,11),CombineModeUnion);
    }
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    if (g.DrawImage(&source, RectF(0,0,310,205), crop.X,crop.Y,crop.Width,crop.Height,UnitPixel) != Ok)
        return nullptr;
    return result;
}

// Original illustration, used when no photograph is built in. It shares the
// normalized view, so the input test overlay and the LED line up with it.
std::unique_ptr<Gdiplus::Bitmap> DrawnView(bool edge, COLORREF shell, ShellFinish finish) {
    using namespace Gdiplus;
    auto solid = [](COLORREF c) { return Color(GetRValue(c), GetGValue(c), GetBValue(c)); };
    const auto graphite = RGB(38,43,52);
    const bool anniversary = finish == ShellFinish::Anniversary;
    const auto middle = anniversary ? RGB(83,89,99) : graphite;
    const auto pad = edge ? RGB(46,52,63) : Mix(shell, RGB(255,255,255), .10f);
    const auto key = edge || anniversary || finish == ShellFinish::Camouflage ? RGB(51,57,68) :
        Mix(shell, RGB(255,255,255), .30f);
    const int brightness = (GetRValue(key)*30 + GetGValue(key)*59 + GetBValue(key)*11)/100;
    const auto ink = brightness >= 130 ? Mix(key, RGB(10,13,21), .72f) : Mix(key, RGB(240,244,252), .76f);

    auto result = std::make_unique<Bitmap>(620, 410, PixelFormat32bppPARGB);
    Graphics g(result.get());
    g.Clear(Color(0,0,0,0));
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.ScaleTransform(2,2);

    GraphicsPath outline;
    AddSilhouette(outline, edge);
    LinearGradientBrush material(PointF(0,0), PointF(0,206),
        solid(Mix(shell, RGB(255,255,255), .16f)), solid(Mix(shell, RGB(0,0,0), .28f)));
    g.FillPath(&material, &outline);
    g.SetClip(&outline);
    if (finish == ShellFinish::Camouflage) {
        auto pixels = CamouflagePattern();
        Bitmap pattern(ArtworkWidth, ArtworkHeight, ArtworkWidth*4, PixelFormat32bppARGB,
            reinterpret_cast<BYTE*>(pixels.data()));
        g.DrawImage(&pattern, RectF(0,0,310,206));
    }
    SolidBrush shoulder(solid(Mix(shell, graphite, .6f)));
    g.FillRectangle(&shoulder, 34.f,0.f,45.f,13.f);
    g.FillRectangle(&shoulder, 231.f,0.f,45.f,13.f);

    // Dark centre between the grips.
    GraphicsPath centre;
    centre.AddBezier(90,8,92,30,95,46,99,56);
    centre.AddBezier(99,56,84,66,62,120,38,206);
    centre.AddLine(38,206,272,206);
    centre.AddBezier(272,206,248,120,226,66,211,56);
    centre.AddBezier(211,56,215,46,218,30,220,8);
    centre.CloseFigure();
    LinearGradientBrush centreFill(PointF(0,0), PointF(0,206), solid(Mix(middle, RGB(255,255,255), .06f)),
        solid(Mix(middle, RGB(0,0,0), .35f)));
    g.FillPath(&centreFill, &centre);

    // The light bar keeps the pure blue that Illuminate looks for.
    GraphicsPath touch;
    touch.AddLine(90.6f,7.f,219.4f,7.f);
    touch.AddLine(219.4f,7.f,210.3f,54.5f);
    touch.AddBezier(210.3f,54.5f,207.5f,65.f,203.f,68.f,194.f,68.f);
    touch.AddLine(194.f,68.f,116.f,68.f);
    touch.AddBezier(116.f,68.f,107.f,68.f,102.5f,65.f,99.7f,54.5f);
    touch.CloseFigure();
    SolidBrush padFill(solid(pad));
    g.FillPath(&padFill, &touch);
    if (finish == ShellFinish::Camouflage) {
        auto pixels = CamouflagePattern();
        Bitmap pattern(ArtworkWidth, ArtworkHeight, ArtworkWidth*4, PixelFormat32bppARGB,
            reinterpret_cast<BYTE*>(pixels.data()));
        const auto state = g.Save();
        g.SetClip(&touch, CombineModeIntersect);
        g.DrawImage(&pattern, RectF(0,0,310,206));
        g.Restore(state);
    }
    Pen seam(Color(90,0,0,0), 1.f);
    g.DrawPath(&seam, &touch);
    Pen light(anniversary ? Color(70,76,88) : Color(24,54,236), 2.6f);
    light.SetStartCap(LineCapRound);
    light.SetEndCap(LineCapRound);
    g.DrawLine(&light, 90.9f,9.f,99.7f,54.5f);
    g.DrawLine(&light, 219.1f,9.f,210.3f,54.5f);
    g.ResetClip();

    SolidBrush keyFill(solid(key));
    Pen rim(Color(120,8,12,20), 1.f);
    Pen glyph(solid(ink), 1.5f);
    glyph.SetLineJoin(LineJoinRound);
    auto disc = [&](float x, float y, float r, const Brush& fill) {
        g.FillEllipse(&fill, x-r, y-r, 2*r, 2*r);
        g.DrawEllipse(&rim, x-r, y-r, 2*r, 2*r);
    };

    // Directional pad: four separate arrow keys around (58,59).
    SolidBrush arrow(solid(ink));
    for (int turn = 0; turn < 4; ++turn) {
        const auto state = g.Save();
        g.TranslateTransform(58,59);
        g.RotateTransform(90.f*turn);
        const PointF cap[]{{-7,-24},{7,-24},{7,-11},{0,-4},{-7,-11}};
        g.FillPolygon(&keyFill, cap, 5);
        g.DrawPolygon(&rim, cap, 5);
        const PointF tip[]{{0,-20},{-3,-15},{3,-15}};
        g.FillPolygon(&arrow, tip, 3);
        g.Restore(state);
    }

    for (const PointF& p : {PointF(231,59), PointF(251,81), PointF(274,60), PointF(251,37)})
        disc(p.X, p.Y, 9.5f, keyFill);
    auto tone = [&](const Color& c) { glyph.SetColor(anniversary ? c : solid(ink)); };
    tone(Color(110,217,180));
    const PointF triangle[]{{251,31.5f},{246,40},{256,40}};
    g.DrawPolygon(&glyph, triangle, 3);
    tone(Color(224,153,211));
    g.DrawRectangle(&glyph, 227.f,55.f,8.f,8.f);
    tone(Color(248,135,146));
    g.DrawEllipse(&glyph, 269.5f,55.5f,9.f,9.f);
    tone(Color(116,180,248));
    g.DrawLine(&glyph, 247.f,77.f,255.f,85.f);
    g.DrawLine(&glyph, 247.f,85.f,255.f,77.f);

    // Create and Options.
    Pen pill(solid(key), 5.f);
    pill.SetStartCap(LineCapRound);
    pill.SetEndCap(LineCapRound);
    g.DrawLine(&pill, 80.f,20.f,82.f,28.f);
    g.DrawLine(&pill, 228.f,20.f,226.f,28.f);

    SolidBrush socket(Color(14,20,30)), stick(Color(47,53,64)), cup(Color(33,38,47));
    for (float x : {105.f, 205.f}) {
        disc(x, 100, 20.5f, socket);
        disc(x, 100, 16.5f, stick);
        disc(x, 100, 11.f, cup);
    }

    // Speaker, home and mute.
    SolidBrush hole(Color(12,16,24)), home(solid(Mix(middle, RGB(255,255,255), .22f)));
    for (int row = 0; row < 2; ++row) for (int i = 0; i < 6-row; ++i)
        g.FillEllipse(&hole, 143.5f+i*4.4f+row*2.2f, 77.f+row*4.4f, 2.4f, 2.4f);
    disc(155, 98, 7.f, home);
    Pen mute(solid(Mix(middle, RGB(255,255,255), .22f)), 3.f);
    mute.SetStartCap(LineCapRound);
    mute.SetEndCap(LineCapRound);
    g.DrawLine(&mute, 149.f,117.f,161.f,117.f);

    if (edge) for (int x : {97,195}) g.FillRectangle(&cup, x,130,18,8);
    Pen border(Color(110,150,166,190), 1.f);
    g.DrawPath(&border, &outline);
    return result;
}

} // namespace

std::span<const ShellVariant> ShellVariants() {
    return Variants;
}

ShellStyle StyleFor(const std::wstring& code) {
    if (code.empty())
        return {L"Colore non disponibile", RGB(101,113,138)};
    // Factory codes in dualshock-tools v2.37, mapped to existing artwork IDs.
    // Keep saved manual colour choices compatible with previous releases.
    static constexpr std::pair<std::wstring_view,std::wstring_view> aliases[] = {
        {L"13",L"N1"}, {L"14",L"N2"}, {L"15",L"N3"}, {L"Z8",L"NE"},
        // Alpine Green EWC 25, rear label, photo 3: https://www.ebay.co.uk/itm/257698039234
        {L"Z9",L"NN"},
        {L"ZA",L"ND"}, {L"ZD",L"NB"}, {L"ZF",L"NA"}, {L"ZH",L"N6"},
        {L"ZI",L"N7"}, {L"ZJ",L"N9"}, {L"ZK",L"N8"}, {L"ZM",L"N4"}
    };
    std::wstring_view artwork=code;
    for (auto [factory,id] : aliases) if (code==factory) { artwork=id; break; }
    for (const auto& variant : Variants) {
        if (artwork == variant.code) return {variant.name, variant.color, variant.finish, variant.code};
    }
    return {L"Colore sconosciuto (" + code + L")", RGB(101,113,138)};
}

// Work in the normalized product view. Preserve the diffuser texture and
// the varying exposure of the photograph instead of stroking a path over it.
static std::unique_ptr<Gdiplus::Bitmap> Illuminate(Gdiplus::Bitmap& source, COLORREF led, bool anniversary) {
    using namespace Gdiplus;
    if (source.GetWidth()!=620 || source.GetHeight()!=410) return {};
    std::unique_ptr<Bitmap> lit(source.Clone(0,0,620,410,PixelFormat32bppPARGB));
    Rect region(0,0,620,145);
    BitmapData data{};
    if (!lit || lit->LockBits(&region,ImageLockModeRead | ImageLockModeWrite,PixelFormat32bppPARGB,&data)!=Ok) return {};
    const float rgb[] = {float(GetRValue(led)), float(GetGValue(led)), float(GetBValue(led))};
    const float peak = *std::max_element(rgb,rgb+3);
    auto fade = [](float t) { t=std::clamp(t,0.f,1.f); return t*t*(3-2*t); };
    for (int y=14; y<145; ++y) {
        auto row = reinterpret_cast<ARGB*>(static_cast<BYTE*>(data.Scan0)+y*data.Stride);
        const float bend = std::max(0,y-109);
        const float center = 178.4f + .193f*y + .012f*bend*bend;
        const float taper = fade((y-18)/13.f)*fade((132-y)/37.f);
        for (int side : {0,1}) for (int x=int(center)-14; x<=int(center)+14; ++x) {
            auto& pixel = row[side ? 619-x : x];
            Color original(pixel);
            if (original.GetA()!=255) continue;
            const float distance = std::abs(x-center);
            const float slot = fade((6.8f-distance)/3.8f)*fade((y-15)/9.f);
            const float r=original.GetR(), g=original.GetG(), b=original.GetB();
            const float blue = std::max(0.f,b-std::max(r,g));
            const float mask = anniversary ? slot : fade((blue-9)/93.f)*fade((6.3f-distance)/3.2f);
            const float exposure = anniversary ? .86f : std::clamp((b-35)/205.f,.14f,1.f);
            const float light = taper*exposure*mask;
            const float spill = .22f*taper*std::exp(-distance*distance/53.f);
            const float neutral = std::min(g,48.f)*.6f;
            auto channel = [&](float material,int c) {
                float base = material + (neutral-material)*mask;
                float energy = light*(rgb[c]*.94f + peak*.22f*light) + spill*rgb[c];
                return BYTE(std::clamp(base + (255-base)*energy/255.f,0.f,255.f));
            };
            const float cleanBlue = b - blue*fade((8.5f-distance)/4.f)*fade((blue-6)/35.f);
            pixel = Color::MakeARGB(255,channel(r,0),channel(g,1),channel(cleanBlue,2));
        }
    }
    lit->UnlockBits(&data);
    return lit;
}

struct PadView {
    std::unique_ptr<Gdiplus::Bitmap> original, illuminated;
    std::optional<COLORREF> color;
};

struct PadArt::Images {
    ULONG_PTR token = 0;
    std::map<std::tuple<bool, COLORREF, ShellFinish, std::wstring>, PadView> cache;

    Images() {
        Gdiplus::GdiplusStartupInput settings;
        if (Gdiplus::GdiplusStartup(&token, &settings, nullptr) != Gdiplus::Ok) token = 0;
    }

    ~Images() {
        cache.clear();
        if (token) Gdiplus::GdiplusShutdown(token);
    }
};

PadArt::PadArt() : images(std::make_unique<Images>()) {}
PadArt::~PadArt() = default;

bool PadArt::Draw(HDC dc, const RECT& panel, bool edge, const ShellStyle& shell, std::optional<COLORREF> led) {
    if (!images->token) return false;
    const auto finish = shell.finish;
    auto [it, inserted] = images->cache.try_emplace({edge, shell.color, finish, shell.code});
    auto& view = it->second;
    if (inserted) {
        view.original = ProductView(edge, shell.code);
        if (!view.original) view.original = DrawnView(edge, shell.color, finish);
    }
    if (!view.original) return false;
    if (led && view.color != led) {
        view.illuminated = Illuminate(*view.original, *led, finish == ShellFinish::Anniversary);
        view.color = led;
    }
    const auto& image = led && view.illuminated ? view.illuminated : view.original;

    constexpr float shadowOffset = 3.f;
    const float sourceWidth = static_cast<float>(image->GetWidth());
    const float sourceHeight = static_cast<float>(image->GetHeight());
    const float scale = std::min((panel.right - panel.left - 12.f) / sourceWidth,
        (panel.bottom - panel.top - 16.f - shadowOffset) / sourceHeight);
    if (scale <= 0) return false;
    const float width = sourceWidth * scale;
    const float height = sourceHeight * scale;
    const Gdiplus::RectF body((panel.left + panel.right - width) / 2,
        (panel.top + panel.bottom - height - shadowOffset) / 2, width, height);
    Gdiplus::RectF shadow = body;
    shadow.Y += shadowOffset;

    Gdiplus::Graphics graphics(dc);
    graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    Gdiplus::ImageAttributes attributes;
    attributes.SetWrapMode(Gdiplus::WrapModeTileFlipXY);
    const Gdiplus::ColorMatrix shadowTint{{
        {0,0,0,0,0}, {0,0,0,0,0}, {0,0,0,0,0}, {0,0,0,.34f,0}, {0,0,0,0,1}
    }};
    attributes.SetColorMatrix(&shadowTint);
    graphics.DrawImage(image.get(), shadow, 0, 0, sourceWidth, sourceHeight, Gdiplus::UnitPixel, &attributes);
    attributes.ClearColorMatrix();
    return graphics.DrawImage(image.get(), body, 0, 0, sourceWidth, sourceHeight, Gdiplus::UnitPixel,
        &attributes) == Gdiplus::Ok;
}

