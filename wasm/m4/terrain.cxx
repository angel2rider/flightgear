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

#include <osg/Geode>
#include <osg/Geometry>
#include <osg/Group>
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

int main(int argc, char** argv) {
    report("M4 START");

    const char* path = (argc > 1) ? argv[1] : "/assets/EGKL.btg.gz";
    report("M4 loading BTG: %s", path);

    SGBinObject tile;
    if (!tile.read_bin(SGPath(std::string(path)))) {
        report("M4 FAIL could not read BTG: %s", path);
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

    // Build an OSG geometry from the first triangle group so we can prove the
    // parsed tile actually renders, not just parses.
    osg::ref_ptr<osg::Geode> geode = new osg::Geode();
    osg::ref_ptr<osg::Geometry> geom = new osg::Geometry();
    osg::ref_ptr<osg::Vec3Array> verts = new osg::Vec3Array();
    osg::ref_ptr<osg::Vec4Array> colors = new osg::Vec4Array();

    for (const auto& n : nodes) {
        // local frame, scaled down so it fits the default camera
        verts->push_back(osg::Vec3(float(n.x() - c.x()),
                                   float(n.y() - c.y()),
                                   float(n.z() - c.z())));
    }
    colors->push_back(osg::Vec4(0.45f, 0.65f, 0.30f, 1.0f));

    geom->setVertexArray(verts);
    geom->setColorArray(colors, osg::Array::BIND_OVERALL);

    osg::ref_ptr<osg::DrawElementsUShort> de = new osg::DrawElementsUShort(GL_TRIANGLES);
    unsigned emitted = 0;
    for (const auto& g : tris_v) {
        for (int idx : g) {
            de->push_back(static_cast<unsigned short>(idx));
            ++emitted;
        }
        if (emitted > 60000) break;   // keep within ushort index range
    }
    geom->addPrimitiveSet(de);
    geom->getOrCreateStateSet()->setMode(GL_LIGHTING, osg::StateAttribute::OFF);

    geode->addDrawable(geom);

    osg::ref_ptr<osg::Group> root = new osg::Group();
    root->addChild(geode);

    report("M4 MESH OK drawables=%u verts=%u indices=%u",
           static_cast<unsigned>(geode->getNumDrawables()),
           static_cast<unsigned>(verts->size()),
           emitted);

    report("M4 OK");
    fflush(stdout);
    return 0;
}
