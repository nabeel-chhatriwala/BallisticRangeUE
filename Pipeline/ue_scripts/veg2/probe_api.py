import unreal
L = unreal.log
def mem(cls, filt=None):
    if isinstance(cls, str):
        if not hasattr(unreal, cls):
            L("PROBE missing %s" % cls); return
        cls = getattr(unreal, cls)
    names = [n for n in dir(cls) if not n.startswith('_') and (filt is None or any(f in n.lower() for f in filt))]
    L("PROBE %s: %s" % (cls.__name__, names))
mem("LandscapeSubsystem")
mem("LandscapeProxy", ['grass', 'nanite', 'lod', 'virtual', 'material'])
mem("LandscapeGrassType")
mem("GrassVariety")
mem("StaticMeshEditorSubsystem", ['lod', 'nanite', 'reduction'])
mem("StaticMesh", ['lod', 'nanite', 'screen'])
mem("MeshNaniteSettings")
mem("Texture2D", ['alpha', 'mip', 'lod', 'compress', 'sharpen', 'bias'])
mem("HierarchicalInstancedStaticMeshComponent", ['cull', 'lod', 'random', 'wpo', 'world_position', 'distance', 'custom'])
for c in ['MaterialExpressionLandscapeGrassOutput','MaterialExpressionPivotPainter2','MaterialExpressionPerInstanceRandom','MaterialExpressionSimpleGrassWind','MaterialExpressionPerInstanceCustomData','MaterialParameterCollection','MaterialExpressionCollectionParameter','MaterialExpressionLandscapeLayerSample','MaterialExpressionVertexInterpolator','MaterialExpressionFoliageInstancedStaticMeshComponent','FoliageInstancedStaticMeshComponent','PCGComponent','StaticMeshReductionSettings','MeshReductionSettings','EditorStaticMeshLibrary','NaniteAssemblyData','MaterialExpressionTwoSidedSign','MaterialExpressionDitherTemporalAA']:
    L("PROBE has %s %s" % (c, hasattr(unreal, c)))
mem("MaterialExpressionLandscapeGrassOutput")
mem("Material", ['nanite', 'displace', 'dither', 'foliage', 'pixel_depth', 'wpo', 'world_position', 'tessel', 'two_sided', 'usage', 'used_with'])
mem("LandscapeProxy")
L("PROBE DONE")
