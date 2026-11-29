import unreal
L = unreal.log
for c in ['MaterialExpressionLocalPosition','MaterialExpressionObjectPositionWS','MaterialExpressionActorPositionWS','MaterialExpressionTime','MaterialExpressionTransform','MaterialExpressionTransformPosition','MaterialExpressionShadowPassSwitch','MaterialExpressionPixelNormalWS','MaterialExpressionPreSkinnedLocalPosition','MaterialExpressionPreSkinnedPosition','MaterialExpressionObjectRadius','MaterialExpressionObjectBounds','MaterialExpressionCameraVectorWS','MaterialExpressionTwoSidedSign','MaterialExpressionScreenPosition','MaterialExpressionDistanceCullFade','MaterialExpressionVertexColor','MaterialExpressionNaniteReplace','MaterialExpressionSphereMask','MaterialExpressionSaturate','MaterialExpressionComponentMask','MaterialExpressionNormalize','MaterialExpressionVertexNormalWS','MaterialExpressionVertexTangentWS','MaterialExpressionLandscapeGrassOutput','LandscapeGrassType','MaterialExpressionRuntimeVirtualTextureSample','TextureCompressionSettings','NaniteShapePreservation','MaterialExpressionFirstPersonOutput','MaterialExpressionSubstrateSlabBSDF']:
    L("P2 %s %s" % (c, hasattr(unreal, c)))
if hasattr(unreal, 'NaniteShapePreservation'):
    L("P2 shape %s" % [e for e in dir(unreal.NaniteShapePreservation) if e.isupper()])
L("P2 tc %s" % [e for e in dir(unreal.TextureCompressionSettings) if e.isupper()])
L("P2 mip %s" % [e for e in dir(unreal.TextureMipGenSettings) if e.isupper()])
for c in ['MaterialExpressionTransform','MaterialExpressionLandscapeGrassOutput','MaterialExpressionCustom','MaterialExpressionTransformPosition']:
    if hasattr(unreal, c):
        o = getattr(unreal, c)
        L("P2 %s props %s" % (c, [n for n in dir(o) if not n.startswith('_') and n not in dir(unreal.MaterialExpression)]))
L("P2 ts %s" % [e for e in dir(unreal.MaterialVectorCoordTransformSource) if e.isupper()] if hasattr(unreal,'MaterialVectorCoordTransformSource') else 'no')
L("P2 td %s" % [e for e in dir(unreal.MaterialVectorCoordTransform) if e.isupper()] if hasattr(unreal,'MaterialVectorCoordTransform') else 'no')
gv = unreal.GrassVariety()
L("P2 grassvariety %s" % gv.to_dict() if hasattr(gv,'to_dict') else '')
L("P2 shadowinval %s" % [n for n in dir(unreal.PrimitiveComponent) if 'invalid' in n.lower() or 'shadow' in n.lower()])
L("P2 DONE")
