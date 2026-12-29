// terrain.cxx - M4: real TerraSync terrain tiles in the browser
//
// SPDX-License-Identifier: GPL-2.0-or-later
//
// M3 proved a real fgdata model renders. This loads real *scenery*: a
// TerraSync tile of the Alps, streamed over HTTP, resolved and decoded by
// SimGear's own terrain readers - ReaderWriterSTG (the .stg tile index) and
// SGReaderWriterBTG (the binary terrain mesh) - and drawn in WebGL2.
//
// What it proves:
//   * SimGear's STG -> BTG -> SGTileGeometryBin path runs under wasm
//   * a real-world 1/8 x 1/8 degree tile (tens of thousands of triangles)
//     renders at ECEF world scale with zero GL errors
//   * SGBucket turns a geodetic position into the tile file name the same
//     way FlightGear's tile manager does
//
// Materials/effects (fgdata Materials + Effects + Shaders) are not wired up
// yet, so the mesh is shaded here from its own positions and normals: terrain
// height tint plus a sun-facing light dot product. The geometry itself is
// entirely SimGear's.
//
// Loading runs in stages of the render loop (one stage per tick), not inside
// main(). That keeps the browser responsive between stages so the page log
// shows how far it got, even if one stage (for example a reader) stalls.

#include <emscripten.h>
#include <SDL2/SDL.h>

#include <osg/Group>
#include <osg/Geometry>
#include <osg/MatrixTransform>
#include <osg/NodeVisitor>
#include <osg/Notify>
#include <osg/Program>
#include <osg/Shader>
#include <osg/StateSet>
#include <osg/Transform>
#include <osgGA/TrackballManipulator>
#include <osgViewer/Viewer>

#include <osgDB/ReadFile>
#include <osgDB/Registry>

#include <simgear/bucket/newbucket.hxx>
#include <simgear/math/SGGeod.hxx>
#include <simgear/math/SGMath.hxx>
#include <simgear/props/props.hxx>
#include <simgear/scene/tgdb/ReaderWriterSTG.hxx>
#include <simgear/scene/tgdb/SGReaderWriterBTG.hxx>
#include <simgear/scene/util/SGReaderWriterOptions.hxx>
#include <simgear/scene/util/SGSceneFeatures.hxx>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <exception>
#include <memory>
#include <string>

namespace {

// ---------------------------------------------------------------------------
// Shaders. The terrain geometry carries no material yet, so we bake a
// per-vertex colour (elevation tint * sun shading) in C++ below and draw it
// with a tiny GLSL ES 1.00 program. Only osg_Vertex and osg_Color are used;
// both are arrays osg::Geometry owns, which OSG binds for a Program.
// ---------------------------------------------------------------------------
static const char* kVertexShader =
    "precision mediump float;\n"
    "attribute vec4 osg_Vertex;\n"
    "attribute vec4 osg_Color;\n"
    "uniform mat4 osg_ModelViewProjectionMatrix;\n"
    "varying vec4 vColor;\n"
    "void main() {\n"
    "  vColor = osg_Color;\n"
    "  gl_Position = osg_ModelViewProjectionMatrix * osg_Vertex;\n"
    "}\n";

static const char* kFragmentShader =
    "precision mediump float;\n"
    "varying vec4 vColor;\n"
    "void main() {\n"
    "  gl_FragColor = vColor;\n"
    "}\n";

// Height ramp (metres above sea level): sea/lowland green -> upland brown ->
// rock grey -> snow.
osg::Vec4 terrainColour(double h)
{
    struct Stop { double h; float r, g, b; };
    static const Stop stops[] = {
        {-500.0, 0.10f, 0.20f, 0.35f},
        {   0.0, 0.20f, 0.38f, 0.20f},
        { 700.0, 0.26f, 0.42f, 0.20f},
        {1500.0, 0.42f, 0.38f, 0.24f},
        {2300.0, 0.52f, 0.46f, 0.42f},
        {2900.0, 0.70f, 0.69f, 0.68f},
        {3600.0, 0.95f, 0.96f, 0.98f},
    };
    const int n = sizeof(stops) / sizeof(stops[0]);
    if (h <= stops[0].h)
        return osg::Vec4(stops[0].r, stops[0].g, stops[0].b, 1.0f);
    if (h >= stops[n - 1].h)
        return osg::Vec4(stops[n - 1].r, stops[n - 1].g, stops[n - 1].b, 1.0f);
    for (int i = 1; i < n; ++i) {
        if (h <= stops[i].h) {
            const double t = (h - stops[i - 1].h) / (stops[i].h - stops[i - 1].h);
            const float f = static_cast<float>(t);
            return osg::Vec4(stops[i - 1].r + (stops[i].r - stops[i - 1].r) * f,
                             stops[i - 1].g + (stops[i].g - stops[i - 1].g) * f,
                             stops[i - 1].b + (stops[i].b - stops[i - 1].b) * f,
                             1.0f);
        }
    }
    return osg::Vec4(1.0f, 1.0f, 1.0f, 1.0f);
}

// Walks the loaded tile, converts every vertex to a geodetic elevation,
// shades it from the normal it already has, and installs the colour array on
// the geometry. Also collects the numbers the log reports.
struct TerrainVisitor : public osg::NodeVisitor {
    unsigned drawables = 0;
    unsigned vertices = 0;
    double minElev = 1e30;
    double maxElev = -1e30;
    osg::Vec3 sunDir;

    TerrainVisitor() : osg::NodeVisitor(TRAVERSE_ALL_CHILDREN) {}

    void apply(osg::Drawable& dr) override
    {
        auto* geom = dynamic_cast<osg::Geometry*>(&dr);
        if (!geom)
            return;
        auto* va = dynamic_cast<osg::Vec3Array*>(geom->getVertexArray());
        if (!va || va->empty())
            return;
        auto* na = dynamic_cast<const osg::Vec3Array*>(geom->getNormalArray());

        ++drawables;
        const osg::Matrix m = osg::computeLocalToWorld(this->getNodePath());
        osg::ref_ptr<osg::Vec4Array> colours = new osg::Vec4Array;
        colours->reserve(va->size());

        for (unsigned i = 0; i < va->size(); ++i) {
            const osg::Vec3 w = va->at(i) * m;
            const SGGeod geod =
                SGGeod::fromCart(SGVec3d(w.x(), w.y(), w.z()));
            const double elev = geod.getElevationM();
            minElev = std::min(minElev, elev);
            maxElev = std::max(maxElev, elev);

            osg::Vec3 n = na ? osg::Matrix::transform3x3(na->at(i), m)
                             : osg::Vec3(w.x(), w.y(), w.z());
            n.normalize();
            const float ndl = std::max(0.0f, n.x() * sunDir.x() +
                                                n.y() * sunDir.y() +
                                                n.z() * sunDir.z());

            osg::Vec4 c = terrainColour(elev);
            const float shade = 0.40f + 0.60f * ndl;
            colours->push_back(
                osg::Vec4(c.r() * shade, c.g() * shade, c.b() * shade, 1.0f));
        }

        geom->setColorArray(colours.get(), osg::Array::BIND_PER_VERTEX);
        vertices += static_cast<unsigned>(va->size());
    }
};

osgViewer::Viewer* g_viewer = nullptr;
int g_phase = 0;
int g_frame = 0;

const SGGeod kViewPos = SGGeod::fromDeg(11.05, 47.07); // Alps, south of Innsbruck
std::unique_ptr<SGBucket> g_bucket;
osg::ref_ptr<osg::Node> g_tile;
osg::ref_ptr<osg::Group> g_root;
osg::ref_ptr<osgGA::TrackballManipulator> g_manip;
osg::Vec3 g_eye;
osg::Vec3 g_centre;
osg::Vec3 g_up;

void fail(const char* what)
{
    std::printf("M4 FAIL: %s\n", what);
    g_phase = 99;
}

void phaseBoot()
{
    const char* glVersion =
        reinterpret_cast<const char*>(glGetString(GL_VERSION));
    std::printf("M4 GL_VERSION: %s\n", glVersion ? glVersion : "(null)");

    SGSceneFeatures* features = SGSceneFeatures::instance();
    features->setTextureCacheActive(false);
    features->setTextureCacheCompressionActive(false);
    features->setVPBActive(false);

    g_bucket.reset(new SGBucket(kViewPos));
    std::printf("M4 position: lat %.3f, lon %.3f\n",
                kViewPos.getLatitudeDeg(), kViewPos.getLongitudeDeg());
    std::printf("M4 bucket: index %s, path %s\n",
                g_bucket->gen_index_str().c_str(),
                g_bucket->gen_base_path().c_str());
    g_phase = 1;
}

void phaseLoadStg()
{
    std::printf("M4 loading %s.stg\n", g_bucket->gen_index_str().c_str());

    osg::ref_ptr<simgear::SGReaderWriterOptions> options =
        new simgear::SGReaderWriterOptions;
    SGPropertyNode_ptr props = new SGPropertyNode;
    props->getNode("/sim/rendering/static-lod/rough", true)->setDoubleValue(30000.0);
    props->getNode("/sim/rendering/plod-minimum-expiry-time-secs", true)->setDoubleValue(60.0);
    props->getNode("/sim/rendering/photoscenery/enabled", true)->setBoolValue(false);
    options->setPropertyNode(props);
    options->getDatabasePathList().clear();
    options->getDatabasePathList().push_back("/assets");
    string_list suffixes;
    suffixes.push_back("Terrain");
    options->setSceneryPathSuffixes(suffixes);
    options->setPluginStringData("SimGear::FG_ROOT", "/assets/fgdata");
    options->setPluginStringData("SimGear::LOD_RANGE_DETAILED", "10000");
    options->setPluginStringData("SimGear::LOD_RANGE_ROUGH", "12000");
    options->setPluginStringData("SimGear::LOD_RANGE_BARE", "30000");
    options->setPluginStringData("SimGear::PAGED_LOD_EXPIRY", "60");
    options->setPluginStringData("SimGear::USE_VBOS", "ON");

    const std::string stgName = g_bucket->gen_index_str() + ".stg";
    try {
        g_tile = osgDB::readRefNodeFile(stgName, options.get());
    } catch (const std::exception& e) {
        std::printf("M4 FAIL: reading %s threw: %s\n", stgName.c_str(), e.what());
        g_phase = 99;
        return;
    } catch (...) {
        fail("reading stg threw an unknown exception");
        return;
    }
    if (!g_tile) {
        std::printf("M4 FAIL: SimGear could not load tile %s\n", stgName.c_str());
        g_phase = 99;
        return;
    }
    std::printf("M4 STG loaded\n");
    g_phase = 2;
}

void phaseShadeTile()
{
    // Sun roughly overhead and a little to the south-west of the tile.
    const SGGeod sunGeod =
        SGGeod::fromDeg(kViewPos.getLongitudeDeg() - 30.0,
                        kViewPos.getLatitudeDeg() - 30.0);
    const SGVec3d sunCart = SGVec3d::fromGeod(sunGeod);
    osg::Vec3 sunDir(sunCart.x(), sunCart.y(), sunCart.z());
    sunDir.normalize();

    TerrainVisitor visitor;
    visitor.sunDir = sunDir;
    g_tile->accept(visitor);
    std::printf("M4 tile loaded: %u drawables, %u vertices\n",
                visitor.drawables, visitor.vertices);
    std::printf("M4 elevation range: %.0f .. %.0f m\n",
                visitor.minElev, visitor.maxElev);

    if (visitor.drawables == 0 || visitor.vertices == 0) {
        fail("tile has no geometry");
        return;
    }
    std::printf("M4 MESH OK\n");

    // Frame the tile in ECEF: the camera sits above the tile centre and looks
    // at it from the south-west.
    const SGGeod centerGeod = g_bucket->get_center();
    const SGVec3d centerCart = SGVec3d::fromGeod(centerGeod);
    g_centre = osg::Vec3(centerCart.x(), centerCart.y(), centerCart.z());
    g_up = g_centre;
    g_up.normalize();
    osg::Vec3 east = osg::Vec3(0.0f, 0.0f, 1.0f) ^ g_up;
    east.normalize();
    osg::Vec3 north = g_up ^ east;
    north.normalize();
    g_eye = g_centre + g_up * 12000.0f - east * 7000.0f - north * 9000.0f;
    std::printf("M4 tile centre: lat %.4f, lon %.4f\n",
                centerGeod.getLatitudeDeg(), centerGeod.getLongitudeDeg());
    g_phase = 3;
}

void phaseSceneGraph()
{
    g_root = new osg::Group;
    g_root->addChild(g_tile.get());
    g_tile = nullptr;
    osg::Program* prog = new osg::Program;
    prog->addShader(new osg::Shader(osg::Shader::VERTEX, kVertexShader));
    prog->addShader(new osg::Shader(osg::Shader::FRAGMENT, kFragmentShader));
    g_root->getOrCreateStateSet()->setAttributeAndModes(prog, osg::StateAttribute::ON);
    std::printf("M4 scene graph ready\n");
    g_phase = 4;
}

void phaseViewerScene()
{
    g_viewer = new osgViewer::Viewer;
    g_viewer->setThreadingModel(osgViewer::ViewerBase::SingleThreaded);
    g_viewer->setSceneData(g_root);
    std::printf("M4 viewer scene set\n");
    g_phase = 5;
}

void phaseViewerWindow()
{
    g_viewer->setUpViewerAsEmbeddedInWindow(0, 0, 960, 600);
    std::printf("M4 viewer window ready\n");
    g_phase = 6;
}

void phaseViewerCamera()
{
    g_manip = new osgGA::TrackballManipulator;
    g_manip->setHomePosition(g_eye, g_centre, g_up);
    g_viewer->setCameraManipulator(g_manip);

    osg::Camera* camera = g_viewer->getCamera();
    camera->setViewport(new osg::Viewport(0, 0, 960, 600));
    camera->setProjectionMatrixAsPerspective(45.0, 960.0 / 600.0, 20.0, 400000.0);
    camera->setClearColor(osg::Vec4(0.05f, 0.07f, 0.10f, 1.0f));
    g_viewer->home();
    std::printf("M4 viewer ready\n");
    g_phase = 7;
}

void tick()
{
    switch (g_phase) {
    case 0: phaseBoot(); return;
    case 1: phaseLoadStg(); return;
    case 2: phaseShadeTile(); return;
    case 3: phaseSceneGraph(); return;
    case 4: phaseViewerScene(); return;
    case 5: phaseViewerWindow(); return;
    case 6: phaseViewerCamera(); return;
    case 99: return;
    default: break;
    }

    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_MOUSEMOTION || e.type == SDL_MOUSEBUTTONDOWN ||
            e.type == SDL_MOUSEBUTTONUP) {
            auto* gw = dynamic_cast<osgViewer::GraphicsWindow*>(
                g_viewer->getCamera()->getGraphicsContext());
            if (!gw)
                continue;
            osgGA::EventQueue& q = *(gw->getEventQueue());
            if (e.type == SDL_MOUSEMOTION)
                q.mouseMotion(e.motion.x, e.motion.y);
            else if (e.type == SDL_MOUSEBUTTONDOWN)
                q.mouseButtonPress(e.button.x, e.button.y, e.button.button);
            else
                q.mouseButtonRelease(e.button.x, e.button.y, e.button.button);
        }
    }

    if (g_frame == 0)
        std::printf("M4 first frame begin\n");
    g_viewer->frame();

    if (g_frame == 0) {
        GLint vp[4] = {0, 0, 0, 0};
        glGetIntegerv(GL_VIEWPORT, vp);
        const GLenum err = glGetError();
        std::printf("M4 GL_VIEWPORT: %d %d %d %d, GL error: 0x%04x\n",
                    vp[0], vp[1], vp[2], vp[3], err);
        if (err == GL_NO_ERROR)
            std::printf("M4 OK: terrain tile in the render loop\n");
        else
            std::printf("M4 FAIL: GL error after first frame\n");
    }
    ++g_frame;
}

} // namespace

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);

    SDL_Init(SDL_INIT_VIDEO);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_Window* window =
        SDL_CreateWindow("FlightGear M4", 0, 0, 960, 600, SDL_WINDOW_OPENGL);
    SDL_GL_CreateContext(window);

    // In a wasm build there is no dynamic plugin loading: register SimGear's
    // scenery readers explicitly, as M3 does for AC3D. Order matters: osgDB
    // tries every registered reader for each file, and ReaderWriterSTG happily
    // accepts the absolute .btg path the STG hands it (it treats any path with
    // a directory as an STG text file). Register the BTG reader first so the
    // .btg is decoded before STG ever sees it; for .stg, BTG rejects the file
    // quickly with a bad-magic error and STG loads it.
    osgDB::Registry::instance()->addReaderWriter(new SGReaderWriterBTG());
    osgDB::Registry::instance()->addReaderWriter(
        new simgear::ReaderWriterSTG());

    emscripten_set_main_loop(tick, -1, 0);
    return 0;
}
