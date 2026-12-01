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
    "  vec3 n = normalize(osg_Normal);\n"
    "  vShade = 0.45 + 0.55 * max(dot(n, normalize(vec3(0.4, 0.8, 0.6))), 0.0);\n"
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
        v->push_back(c - a * s - b * s);
        v->push_back(c - a * s + b * s);
        v->push_back(c + a * s + b * s);
        v->push_back(c + a * s - b * s);
        for (int i = 0; i < 4; ++i) n->push_back(nrm);
    }

    osg::Geometry* g = new osg::Geometry;
    g->setVertexArray(v);
    g->setNormalArray(n, osg::Array::BIND_PER_VERTEX);

    for (int f = 0; f < 6; ++f) {
        osg::DrawElementsUShort* de = new osg::DrawElementsUShort(GL_TRIANGLES);
        unsigned short base = f * 4;
        de->push_back(base + 0); de->push_back(base + 1); de->push_back(base + 2);
        de->push_back(base + 0); de->push_back(base + 2); de->push_back(base + 3);
        g->addPrimitiveSet(de);
    }

    g->setUseVertexBufferObjects(true);
    g->setUseDisplayList(false);
    return g;
}

static osgViewer::Viewer* g_viewer = nullptr;

static void frame()
{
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
        "FlightGear M0", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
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
    g_viewer->setCameraManipulator(new osgGA::TrackballManipulator);
    g_viewer->setSceneData(root);
    g_viewer->setUpViewerAsEmbeddedInWindow(0, 0, width, height);

    std::printf("M0 OK: scene graph built, entering render loop\n");
    emscripten_set_main_loop(frame, -1, 0);
    return 0;
}
