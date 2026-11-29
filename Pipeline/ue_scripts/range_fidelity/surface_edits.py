"""Apply the same edits to the published custom expressions and their authoring sources."""
TERRAIN = {
    "// ENV2: lawn macro variation (reads at 20-400 m)":"float pastureCuring = 0.0;\n// ENV2: lawn macro variation (reads at 20-400 m)",
    "float wetk = saturate(env.r * 1.2);":"pastureCuring = smoothstep(0.23, 0.72, 0.55 * dryp + 0.45 * bigt);\n\t\tfloat wetk = saturate(env.r * 1.2);",
    "alb = lerp(alb, blade, graze * grass_all);": """// Keep the scanned turf and its spatial colour at a grazing angle. The blade proxy
// describes canopy shading, but replacing the entire surface here erases worn patches.
float turfWeight = saturate((w[0] + w[1]) / wsum);
alb = lerp(alb, blade, graze * turfWeight * 0.38);
float curing = pastureCuring;
float dryEdge = saturate(0.76 * curing + 0.25 * env.a + 0.32 * pw) * (1.0 - 0.67 * env.r);
float3 strawTint = alb * float3(1.27, 1.10, 0.80) + float3(0.092, 0.059, 0.014);
alb = lerp(alb, strawTint, turfWeight * dryEdge);
""",
    "float spec = lerp(0.35, 0.0, grass_all * (0.5 + 0.5 * graze));":
    "float spec = lerp(0.35, 0.19, grass_all * (0.5 + 0.5 * graze));",
    "Rough = lerp(rough, 1.0, grass_all * graze);":"Rough = lerp(rough, 0.91, grass_all * graze);",
    "AOut = lerp(1.0, ao, 0.85 * det) * lerp(1.0, 0.55, grass_all * graze);":
    "AOut = lerp(1.0, ao, 0.85 * det) * lerp(1.0, 0.83, grass_all * graze);",
}
GRASS = {
    "float ao = lerp(0.35, 1.0, saturate(VC.r * 1.4));": """// Echo the soil's dry patches on the living blades while retaining a green root.
float curing = smoothstep(0.23, 0.72, 0.55 * dryp + 0.45 * bigt);
float dryEdge = saturate(0.76 * curing + 0.25 * env.a) * (1.0 - 0.67 * env.r);
float tip = lerp(0.38, 1.0, smoothstep(0.1, 0.85, VC.r));
c = lerp(c, c * float3(1.27, 1.10, 0.80) + float3(0.092, 0.059, 0.014), dryEdge * tip);
float ao = lerp(0.43, 1.0, saturate(VC.r * 1.4));"""
}
def update(text, replacements):
    for source, dest in replacements.items():
        if dest in text:
            continue
        if text.count(source) != 1:
            raise ValueError("Unexpected source for: " + source)
        text = text.replace(source,dest)
    return text
