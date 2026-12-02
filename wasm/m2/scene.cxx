// smoke.cxx - M0 toolchain proof for the FlightGear browser port
//
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Deliberately minimal: it proves that the exact rendering stack FlightGear
// needs works under WebAssembly before any FlightGear source is touched.
//
// What it exercises:
//   * OpenSceneGraph built with OPENGL_PROFILE=GLES2
//   * an Emscripten WebGL2 context (MIN/MAX_WEBGL_VERSION=2)
//   * VBO geometry + a GLSL ES shader (no fixed-function pipeline exists)
//   * osgViewer::Viewer in SingleThreaded mode, driven from an SDL2 loop
//   * osgGA::TrackballManipulator mouse input
//
// It builds its geometry procedurally so it does not depend on osgDB plugins
// being registered correctly; plugin loading is verified separately.

#include <emscripten.h>
#include <emscripten/html5.h>
#include <SDL2/SDL.h>

#include <osg/Geode>
#include <osg/Geometry>
#include <osg/Group>
#include <osg/Program>
#include <osg/Shader>
#include <osg/StateSet>
#include <osg/Notify>

#include <osgGA/TrackballManipulator>
#include <osgViewer/Viewer>

// SimGear's graphics library: linking it here proves the scene stack and the
// renderer coexist in one wasm module, which every later milestone needs.
#include <simgear/scene/util/SGSceneFeatures.hxx>
#include <simgear/scene/util/SGSceneUserData.hxx>

#include <cstdio>

// ---------------------------------------------------------------------------
// Shaders. GLSL ES 1.00 is what a GLES2-profile OSG expects; a WebGL2 context
// still accepts it. osg_* names are the attributes/uniforms OSG binds for us.
// ---------------------------------------------------------------------------
static const char* kVertexShader =
    "precision mediump float;\n"
    "attribute vec4 osg_Vertex;\n"
    "attribute vec3 osg_Normal;\n"
    "uniform mat4 osg_ModelViewProjectionMatrix;\n"
    "varying vec3 vNormal;\n"
    "varying float vShade;\n"
    "void main() {\n"
    "  vNormal = osg_Normal;\n"
    // Shade from the object-space position: the cube is centred at the origin,

    // so each face gets a distinct lighting value. osg_Normal is not reliably

    // bound on this OSG/GLES2 path, so it is not used for shading here.

    "  vec3 n = normalize(osg_Vertex.xyz);\n"
    "  vShade = 0.40 + 0.60 * max(dot(n, normalize(vec3(0.45, 0.75, 0.50))), 0.0);\n"
    "  gl_Position = osg_ModelViewProjectionMatrix * osg_Vertex;\n"
    "}\n";

static const char* kFragmentShader =
    "precision mediump float;\n"
    "varying vec3 vNormal;\n"
    "varying float vShade;\n"
    "void main() {\n"
    "  gl_FragColor = vec4(vec3(0.35, 0.62, 0.95) * vShade, 1.0);\n"
    "}\n";

static osg::Program* makeProgram()
{
    osg::Program* prog = new osg::Program;
    prog->addShader(new osg::Shader(osg::Shader::VERTEX, kVertexShader));
    prog->addShader(new osg::Shader(osg::Shader::FRAGMENT, kFragmentShader));
    return prog;
}

// ---------------------------------------------------------------------------
// A cube with per-face normals. Vertex arrays go to VBO/EBO because display
// lists do not exist in WebGL and would force Emscripten's FULL_ES2 emulation.
// ---------------------------------------------------------------------------
static osg::Geometry* makeCube(float s)
{
    osg::Vec3Array* v = new osg::Vec3Array;
    osg::Vec3Array* n = new osg::Vec3Array;

    const osg::Vec3 faces[6] = {
        osg::Vec3(1, 0, 0), osg::Vec3(-1, 0, 0),
        osg::Vec3(0, 1, 0), osg::Vec3(0, -1, 0),
        osg::Vec3(0, 0, 1), osg::Vec3(0, 0, -1),
    };
    const osg::Vec3 up = osg::Vec3(0, 0, 1);
    const osg::Vec3 right = osg::Vec3(1, 0, 0);

    for (int f = 0; f < 6; ++f) {
        osg::Vec3 nrm = faces[f];
        osg::Vec3 a = up;
        osg::Vec3 b = right;
        if (fabs(nrm.z()) > 0.5f) {
            a = osg::Vec3(0, 1, 0);
            b = osg::Vec3(1, 0, 0);
        } else if (fabs(nrm.y()) > 0.5f) {
            a = osg::Vec3(0, 0, 1);
            b = osg::Vec3(1, 0, 0);
        } else {
            a = osg::Vec3(0, 0, 1);
            b = osg::Vec3(0, 1, 0);
        }
        a.normalize();
        b.normalize();

        osg::Vec3 c = nrm * s;
        // Two triangles per face, six vertices, in winding order. DrawArrays
        // consumes vertices sequentially, so each face must stand alone.
        const osg::Vec3 corners[6] = {
            c - a * s - b * s,
            c + a * s - b * s,
            c + a * s + b * s,
            c - a * s - b * s,
            c + a * s + b * s,
            c - a * s + b * s,
        };
        for (int i = 0; i < 6; ++i) {
            v->push_back(corners[i]);
            n->push_back(nrm);
        }
    }

    osg::Geometry* g = new osg::Geometry;
    g->setVertexArray(v);
    g->setNormalArray(n, osg::Array::BIND_PER_VERTEX);

    // Indexed draws, one element buffer per face. This is the shape real models
    // and terrain tiles take, and it is what exposed the element-buffer bug in
    // osg::VertexArrayState::bindElementBufferObject (see wasm/patches). Six
    // separate EBOs is deliberate: a single one never failed.
    for (int f = 0; f < 6; ++f) {
        osg::DrawElementsUShort* de = new osg::DrawElementsUShort(GL_TRIANGLES);
        const unsigned short base = static_cast<unsigned short>(f * 6);
        de->push_back(base + 0); de->push_back(base + 1); de->push_back(base + 2);
        de->push_back(base + 3); de->push_back(base + 4); de->push_back(base + 5);
        g->addPrimitiveSet(de);
    }

    g->setUseVertexBufferObjects(true);
    g->setUseDisplayList(false);
    return g;
}

static osgViewer::Viewer* g_viewer = nullptr;

static void frame()
{
    static bool reported = false;

    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_MOUSEMOTION || e.type == SDL_MOUSEBUTTONDOWN ||
            e.type == SDL_MOUSEBUTTONUP) {
            osgViewer::GraphicsWindow* gw =
                dynamic_cast<osgViewer::GraphicsWindow*>(
                    g_viewer->getCamera()->getGraphicsContext());
            if (!gw) continue;
            osgGA::EventQueue& q = *(gw->getEventQueue());
            if (e.type == SDL_MOUSEMOTION) {
                q.mouseMotion(e.motion.x, e.motion.y);
            } else if (e.type == SDL_MOUSEBUTTONDOWN) {
                q.mouseButtonPress(e.button.x, e.button.y, e.button.button);
            } else {
                q.mouseButtonRelease(e.button.x, e.button.y, e.button.button);
            }
        }
    }
    g_viewer->frame();

    if (!reported) {
        // One-shot evidence from inside the wasm module: what the GL state and
        // camera actually ended up as after the first frame.
        GLint vp[4] = {0, 0, 0, 0};
        glGetIntegerv(GL_VIEWPORT, vp);
        std::printf("M2 GL_VIEWPORT after frame: %d %d %d %d\n", vp[0], vp[1], vp[2], vp[3]);
        std::printf("M2 GL error: 0x%04x\n", glGetError());
        reported = true;
    }
}

int main()
{
    if (SDL_Init(SDL_INIT_VIDEO) < 0) {
        std::printf("M0 FAIL: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    std::atexit(SDL_Quit);

    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

    const int width = 960;
    const int height = 600;

    SDL_Window* window = SDL_CreateWindow(
        "FlightGear M2", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        width, height, SDL_WINDOW_OPENGL);
    if (!window) {
        std::printf("M0 FAIL: SDL_CreateWindow: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GLContext ctx = SDL_GL_CreateContext(window);
    if (!ctx) {
        std::printf("M0 FAIL: SDL_GL_CreateContext: %s\n", SDL_GetError());
        return 1;
    }

    // Report what the browser actually gave us - this is the evidence that
    // matters for the port.
    const char* glVersion = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    const char* glVendor = reinterpret_cast<const char*>(glGetString(GL_VENDOR));
    std::printf("M2 SimGear scene: initialising\n");
    SGSceneFeatures* features = SGSceneFeatures::instance();
    features->setTextureCacheActive(false);
    features->setTextureCacheCompressionActive(false);
    features->setVPBActive(false);
    std::printf("M2 SimGear scene: features initialised (max texture size %d, VPB %s)\n",
                features->getMaxTextureSize(),
                features->getVPBActive() ? "on" : "off");

    std::printf("M0 GL_VERSION: %s\n", glVersion ? glVersion : "(null)");
    std::printf("M0 GL_VENDOR:  %s\n", glVendor ? glVendor : "(null)");

    osg::ref_ptr<osg::Group> root = new osg::Group;
    osg::ref_ptr<osg::Geode> geode = new osg::Geode;
    geode->addDrawable(makeCube(1.0f));
    root->addChild(geode);

    osg::StateSet* ss = root->getOrCreateStateSet();
    ss->setAttributeAndModes(makeProgram(), osg::StateAttribute::ON);

    g_viewer = new osgViewer::Viewer;
    // SingleThreaded is required: OSG's threaded viewers assume real threads.
    g_viewer->setThreadingModel(osgViewer::ViewerBase::SingleThreaded);
    // Home view from an angle: a cube viewed face-on is indistinguishable from
    // a flat square, so prove three faces with distinct shading instead.
    osg::ref_ptr<osgGA::TrackballManipulator> manip = new osgGA::TrackballManipulator;
    manip->setHomePosition(osg::Vec3(2.6f, -2.6f, 2.0f),   // eye
                           osg::Vec3(0.0f, 0.0f, 0.0f),   // centre
                           osg::Vec3(0.0f, 0.0f, 1.0f));  // up
    g_viewer->setCameraManipulator(manip);
    g_viewer->setSceneData(root);
    g_viewer->setUpViewerAsEmbeddedInWindow(0, 0, width, height);

    // An embedded window starts with a 0x0 size, which leaves the camera's
    // aspect ratio as 0/0 and collapses the projection matrix to NaN, so the
    // geometry is submitted but never lands on screen. Set both explicitly.
    osg::Camera* camera = g_viewer->getCamera();
    camera->setViewport(new osg::Viewport(0, 0, width, height));
    camera->setProjectionMatrixAsPerspective(45.0, double(width) / double(height),
                                             0.5, 100.0);
    camera->setClearColor(osg::Vec4(0.06f, 0.09f, 0.13f, 1.0f));

    g_viewer->home();

    std::printf("M2 canvas %dx%d, aspect %.3f\n", width, height,
                double(width) / double(height));

    std::printf("M2 OK: OSG + SimGear scene linked, entering render loop\n");
    emscripten_set_main_loop(frame, -1, 0);
    return 0;
}
