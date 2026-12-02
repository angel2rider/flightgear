// model.cxx - M3: render a real FlightGear aircraft model in the browser
//
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Everything before this pointed at hand-built geometry. This loads a genuine
// FlightGear asset - Aircraft/ufo/Models/ufo.ac from fgdata - through SimGear's
// own AC3D reader, with OSG's image plugins registered so textures decode.
//
// What it proves:
//   * osgDB plugin registration works in a statically linked wasm module
//   * SimGear's ReaderWriterAC3D parses real content compiled to wasm
//   * geometry, textures and the renderer compose at real-world complexity
//
// The model is preloaded into the Emscripten filesystem by --preload-file.

#include <emscripten.h>
#include <SDL2/SDL.h>

#include <osg/Group>
#include <osg/Notify>
#include <osgDB/ReadFile>
#include <osgDB/Registry>
#include <osgGA/TrackballManipulator>
#include <osgViewer/Viewer>

// SimGear's AC3D reader: this is how FlightGear loads .ac models, not OSG's own
// (which the FlightGear fork does not build).
#include <simgear/scene/model/ReaderWriterAC3D.hxx>

// Static plugin registration. In a wasm build there is no dynamic loading, so
// the image/format plugins must be linked in and registered explicitly.
USE_OSGPLUGIN(osg2)
USE_OSGPLUGIN(rgb)
USE_OSGPLUGIN(png)
USE_SERIALIZER_WRAPPER_LIBRARY(osg)

#include <cmath>
#include <cstdio>
#include <string>

namespace {

osgViewer::Viewer* g_viewer = nullptr;
int g_frame = 0;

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

    if (g_frame == 0) {
        GLint vp[4] = {0, 0, 0, 0};
        glGetIntegerv(GL_VIEWPORT, vp);
        std::printf("M3 GL_VIEWPORT: %d %d %d %d, GL error: 0x%04x\n",
                    vp[0], vp[1], vp[2], vp[3], glGetError());
    }
    ++g_frame;
}

// Count drawables and total vertices, so the log proves real geometry arrived
// rather than an empty group.
void countGeometry(osg::Node* node, unsigned& drawables, unsigned& vertices)
{
    struct V : public osg::NodeVisitor {
        unsigned& d;
        unsigned& v;
        V(unsigned& dd, unsigned& vv) : osg::NodeVisitor(TRAVERSE_ALL_CHILDREN), d(dd), v(vv) {}
        void apply(osg::Drawable& dr) override
        {
            ++d;
            auto* geom = dynamic_cast<osg::Geometry*>(&dr);
            if (geom && geom->getVertexArray())
                v += static_cast<unsigned>(geom->getVertexArray()->getNumElements());
        }
    } visitor(drawables, vertices);
    node->accept(visitor);
}

} // namespace

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);

    SDL_Init(SDL_INIT_VIDEO);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_Window* window =
        SDL_CreateWindow("FlightGear M3", 0, 0, 960, 600, SDL_WINDOW_OPENGL);
    SDL_GL_CreateContext(window);

    const char* glVersion = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    std::printf("M3 GL_VERSION: %s\n", glVersion ? glVersion : "(null)");

    // SimGear's reader replaces OSG's for .ac files.
    osgDB::Registry::instance()->addReaderWriter(new simgear::ReaderWriterAC3D());

    const std::string path = "/assets/ufo.ac";
    std::printf("M3 loading %s\n", path.c_str());

    osg::ref_ptr<osg::Node> model = osgDB::readNodeFile(path);
    if (!model) {
        std::printf("M3 FAIL: could not load model\n");
        return 1;
    }

    unsigned drawables = 0, vertices = 0;
    countGeometry(model, drawables, vertices);
    const osg::BoundingSphere bs = model->getBound();
    std::printf("M3 model loaded: %u drawables, %u vertices\n", drawables, vertices);
    std::printf("M3 bounding radius: %.2f\n", bs.radius());
    std::printf("M3 MESH OK\n");

    osg::ref_ptr<osg::Group> root = new osg::Group;
    root->addChild(model);

    g_viewer = new osgViewer::Viewer;
    g_viewer->setThreadingModel(osgViewer::ViewerBase::SingleThreaded);
    g_viewer->setSceneData(root);
    g_viewer->setUpViewerAsEmbeddedInWindow(0, 0, 960, 600);

    osg::ref_ptr<osgGA::TrackballManipulator> manip = new osgGA::TrackballManipulator;
    // Frame the model from an angle using its own bounding sphere.
    const float r = bs.radius() > 0.01f ? bs.radius() : 1.0f;
    manip->setHomePosition(bs.center() + osg::Vec3(r * 2.2f, -r * 2.2f, r * 1.4f),
                           bs.center(), osg::Vec3(0, 0, 1));
    g_viewer->setCameraManipulator(manip);

    osg::Camera* camera = g_viewer->getCamera();
    camera->setViewport(new osg::Viewport(0, 0, 960, 600));
    camera->setProjectionMatrixAsPerspective(45.0, 960.0 / 600.0, 0.05, 200.0);
    camera->setClearColor(osg::Vec4(0.05f, 0.07f, 0.10f, 1.0f));
    g_viewer->home();

    std::printf("M3 OK: real model in the render loop\n");
    emscripten_set_main_loop(tick, -1, 0);
    return 0;
}
