// m4/terrain.cxx -- M4 terrain milestone: load a real BTG tile through
// SimGear's own SGBinObject reader and build an osg scene graph from it.
//
// This deliberately uses ONLY SimGearCore (SGBinObject) and OSG -- it does not
// link SimGearScene, so the GLES2 rendering path works without the CURL /
// c-ares / lzma dependency chain that ReaderWriterSPT pulls in.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <iostream>
#include <algorithm>
#include <cmath>

#include <emscripten.h>
#include <SDL2/SDL.h>

#include <osg/GL>
#include <osg/Camera>
#include <osg/Geode>
#include <osg/Geometry>
#include <osg/Group>
#include <osg/Viewport>
#include <osgGA/TrackballManipulator>
#include <osgViewer/Viewer>
#include <osgDB/ReadFile>

#include <simgear/io/sg_binobj.hxx>
#include <simgear/bucket/newbucket.hxx>
#include <simgear/misc/sg_path.hxx>
#include <simgear/math/SGGeometry.hxx>
#include <simgear/math/SGGeod.hxx>

extern "C" {
    void emscripten_force_file_load(void);
}

// Count what we actually parsed, so the page can report it.
struct TileStats {
    unsigned numBtgObjects;
    unsigned numVertices;
    unsigned numTriangles;
    unsigned numPoints;
    unsigned numMaterials;
};

static void report(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
    fflush(stdout);
}

namespace {

osgViewer::Viewer* g_viewer = nullptr;
unsigned g_reportedGlError = 0;
bool g_reportedFirstFrame = false;

// Runs at the very end of the render stage, BEFORE osgViewer swaps buffers.
// Reading pixels after frame() returns is a race: WebGL makes the drawing
// buffer undefined once it is presented, so the readback could see only the
// clear colour and report a blank scene that actually rendered fine. Reading
// here also lets us prove rasterisation instead of trusting glGetError(), which
// the ?glcheck=1 JS tracer consumes after every call (so it always reads 0).
struct PixelProbeCallback : public osg::Camera::DrawCallback
{
    void operator()(osg::RenderInfo& renderInfo) const override
    {
        if (g_reportedFirstFrame) return;
        g_reportedFirstFrame = true;

        GLint vp[4] = {0, 0, 0, 0};
        glGetIntegerv(GL_VIEWPORT, vp);
        g_reportedGlError = static_cast<unsigned>(glGetError());

        const int w = vp[2] > 0 ? vp[2] : 0;
        const int h = vp[3] > 0 ? vp[3] : 0;
        unsigned nonBg = 0, sampled = 0;
        if (w > 0 && h > 0) {
            std::vector<unsigned char> px(static_cast<size_t>(w) * h * 4);
            glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
            // Clear colour is (0.05,0.07,0.10) -> (13,18,26). Any fragment far
            // from it means real geometry reached the framebuffer.
            const int cr = 13, cg = 18, cb = 26;
            for (int y = 0; y < h; y += 2) {
                for (int x = 0; x < w; x += 2) {
                    const size_t i = (static_cast<size_t>(y) * w + x) * 4;
                    const int dr = int(px[i]) - cr;
                    const int dg = int(px[i + 1]) - cg;
                    const int db = int(px[i + 2]) - cb;
                    ++sampled;
                    if (dr * dr + dg * dg + db * db > 9 * 9) ++nonBg;
                }
            }
        }

        report("M4 RENDER PIXELS nonbg=%u sampled=%u", nonBg, sampled);
        if (nonBg == 0) {
            report("M4 RENDER BLANK: no fragment differs from the clear colour");
        } else {
            report("M4 RENDER OK viewport=%dx%d gl_error=0x%04x",
                   vp[2], vp[3], g_reportedGlError);
        }
    }
};

// One iteration of the browser render loop: pump SDL input into OSG's event
// queue, then draw a frame. Without this the mesh is built but never shown.
void tick()
{
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_MOUSEMOTION || e.type == SDL_MOUSEBUTTONDOWN ||
            e.type == SDL_MOUSEBUTTONUP) {
            auto* gw = dynamic_cast<osgViewer::GraphicsWindow*>(
                g_viewer->getCamera()->getGraphicsContext());
            if (!gw) continue;
            osgGA::EventQueue& q = *(gw->getEventQueue());
            if (e.type == SDL_MOUSEMOTION)
                q.mouseMotion(e.motion.x, e.motion.y);
            else if (e.type == SDL_MOUSEBUTTONDOWN)
                q.mouseButtonPress(e.button.x, e.button.y, e.button.button);
            else
                q.mouseButtonRelease(e.button.x, e.button.y, e.button.button);
        }
    }

    g_viewer->frame();
}

} // namespace

int main(int argc, char** argv) {
    report("M4 START");

    // argv arrives from mod.callMain(): Emscripten prepends the program name
    // (argv[0] == "fgfs"), so argv[1] is the FIRST launcher option, not a
    // path. Only --btg= selects the tile; every other launcher option
    // (--aircraft=, --airport=, --runway=, --parking-id=, --timeofday=,
    // --geometry= ...) belongs to src/Main/options.cxx and is ignored here.
    std::string path = "/assets/EGKL.btg.gz";
    for (int i = 0; i < argc; ++i) {
        if (!argv[i]) continue;
        const std::string arg(argv[i]);
        const std::string key("--btg=");
        if (arg.compare(0, key.size(), key) == 0 && arg.size() > key.size()) {
            path = arg.substr(key.size());
        }
        report("M4 argv[%d]: %s", i, argv[i]);
    }
    report("M4 loading BTG: %s", path.c_str());

    SGBinObject tile;
    if (!tile.read_bin(SGPath(path))) {
        report("M4 FAIL could not read BTG: %s", path.c_str());
        return 1;
    }

    const std::vector<SGVec3d>& nodes = tile.get_wgs84_nodes();
    const auto& tris_v  = tile.get_tris_v();
    const auto& tris_n  = tile.get_tris_n();
    const auto& tri_materials = tile.get_tri_materials();

    unsigned nTri = 0;
    for (const auto& g : tris_v) nTri += static_cast<unsigned>(g.size());

    report("M4 BTG OK");
    report("M4 version: %u", tile.get_version());
    report("M4 vertices: %u", static_cast<unsigned>(nodes.size()));
    report("M4 triangles: %u", nTri);
    report("M4 tri-groups: %u", static_cast<unsigned>(tris_v.size()));
    report("M4 materials: %u", static_cast<unsigned>(tri_materials.size()));
    report("M4 gbs_center: %.3f %.3f %.3f",
           tile.get_gbs_center().x(), tile.get_gbs_center().y(), tile.get_gbs_center().z());
    report("M4 gbs_radius: %.1f", static_cast<double>(tile.get_gbs_radius()));

    const SGVec3d c = tile.get_gbs_center();
    const SGGeod geod = SGGeod::fromCart(c);
    report("M4 tile centre: lon %.4f lat %.4f",
           geod.getLongitudeDeg(), geod.getLatitudeDeg());

    // Build an OSG geometry from the tile so we can prove the parsed tile
    // actually renders, not just parses.
    osg::ref_ptr<osg::Geode> geode = new osg::Geode();

    // Work in a tile-local frame centred on gbs_center: the WGS84 coordinates
    // are ~4e6 m from the origin, which throws away float precision.
    osg::ref_ptr<osg::Vec3Array> verts = new osg::Vec3Array();
    verts->reserve(nodes.size());
    for (const auto& n : nodes) {
        verts->push_back(osg::Vec3(float(n.x() - c.x()),
                                   float(n.y() - c.y()),
                                   float(n.z() - c.z())));
    }

    // Stress-test shading with a ramp along the tile's height range so the mesh
    // has visible relief rather than a single flat colour.
    float zmin = 1e30f, zmax = -1e30f;
    for (const auto& v : *verts) {
        zmin = std::min(zmin, v.z());
        zmax = std::max(zmax, v.z());
    }
    const float zspan = (zmax - zmin) > 1e-3f ? (zmax - zmin) : 1.0f;

    osg::ref_ptr<osg::Vec4Array> colors = new osg::Vec4Array();
    colors->reserve(verts->size());
    for (const auto& v : *verts) {
        const float t = (v.z() - zmin) / zspan;   // 0 = lowest, 1 = highest
        colors->push_back(osg::Vec4(0.25f + 0.45f * t,
                                    0.50f + 0.25f * t,
                                    0.20f + 0.10f * t,
                                    1.0f));
    }

    osg::ref_ptr<osg::Geometry> geom = new osg::Geometry();
    geom->setVertexArray(verts);
    geom->setColorArray(colors, osg::Array::BIND_PER_VERTEX);

    // 16-bit indices only hold 65536 vertices. EGKL needs 490, but other tiles
    // are far larger, so pick the index width from the actual vertex count
    // instead of truncating geometry.
    const bool useUShort = verts->size() <= 65536u;
    osg::ref_ptr<osg::DrawElementsUInt> deu;
    osg::ref_ptr<osg::DrawElementsUShort> de;
    if (useUShort) de  = new osg::DrawElementsUShort(GL_TRIANGLES);
    else           deu = new osg::DrawElementsUInt(GL_TRIANGLES);

    unsigned emitted = 0;
    for (const auto& g : tris_v) {
        for (int idx : g) {
            if (idx < 0 || static_cast<unsigned>(idx) >= verts->size()) continue;
            if (useUShort) de->push_back(static_cast<unsigned short>(idx));
            else           deu->push_back(static_cast<unsigned>(idx));
            ++emitted;
        }
    }
    geom->addPrimitiveSet(useUShort ? static_cast<osg::PrimitiveSet*>(de.get())
                                    : static_cast<osg::PrimitiveSet*>(deu.get()));
    geom->getOrCreateStateSet()->setMode(GL_LIGHTING, osg::StateAttribute::OFF);

    // WebGL2 forbids client-side vertex arrays: glVertexPointer/glVertexAttribPointer
    // must receive a buffer-object offset, never a CPU pointer. osg::Geometry's
    // constructor defaults _useVertexBufferObjects to false, so without this the
    // draw emits raw heap pointers and every call fails with
    // INVALID_OPERATION "no buffer is bound to enabled attribute" while the
    // frame still "completes" -- a blank canvas that looks like success.
    // Must be called after addPrimitiveSet so the DrawElements also gets an EBO.
    geom->setUseVertexBufferObjects(true);

    geode->addDrawable(geom);

    osg::ref_ptr<osg::Group> root = new osg::Group();
    root->addChild(geode);

    report("M4 MESH OK drawables=%u verts=%u indices=%u zspan=%.1f",
           static_cast<unsigned>(geode->getNumDrawables()),
           static_cast<unsigned>(verts->size()), emitted,
           static_cast<double>(zspan));

    // ---- real renderer: this is the part the probe was missing -------------
    SDL_Init(SDL_INIT_VIDEO);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_Window* window =
        SDL_CreateWindow("FlightGear M4", 0, 0, 960, 600, SDL_WINDOW_OPENGL);
    if (!window) {
        report("M4 FAIL SDL window: %s", SDL_GetError());
        return 1;
    }
    SDL_GL_CreateContext(window);

    const char* glVersion = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    report("M4 GL_VERSION: %s", glVersion ? glVersion : "(null)");

    g_viewer = new osgViewer::Viewer;
    g_viewer->setThreadingModel(osgViewer::ViewerBase::SingleThreaded);
    g_viewer->setSceneData(root);
    g_viewer->setUpViewerAsEmbeddedInWindow(0, 0, 960, 600);

    const osg::BoundingSphere bs = root->getBound();
    const float r = bs.radius() > 0.01f ? bs.radius() : 1.0f;
    osg::ref_ptr<osgGA::TrackballManipulator> manip = new osgGA::TrackballManipulator;
    manip->setHomePosition(bs.center() + osg::Vec3(r * 1.8f, -r * 1.8f, r * 1.1f),
                           bs.center(), osg::Vec3(0, 0, 1));
    g_viewer->setCameraManipulator(manip);

    osg::Camera* camera = g_viewer->getCamera();
    camera->setViewport(new osg::Viewport(0, 0, 960, 600));
    camera->setProjectionMatrixAsPerspective(45.0, 960.0 / 600.0, 0.05, 200.0);
    camera->setClearColor(osg::Vec4(0.05f, 0.07f, 0.10f, 1.0f));
    camera->setFinalDrawCallback(new PixelProbeCallback);
    g_viewer->home();

    report("M4 OK");
    fflush(stdout);
    emscripten_set_main_loop(tick, -1, 0);
    return 0;
}
