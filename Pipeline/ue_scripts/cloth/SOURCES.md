# W9 MHCLOTH texture sources and licences

All scanned fabric material sets are from **Poly Haven** (https://polyhaven.com), licence **CC0 1.0** (public domain; Poly Haven licence page:
https://polyhaven.com/license). Downloaded 2026-11-29 via the public API (https://api.polyhaven.com/files/<id>), 2K maps: diffuse / albedo,
nor_dx (DirectX normal), rough, ao, disp. Physical sizes are Poly Haven's measured `dimensions` (mm). The raw downloads were deleted
after packing; `prep_fabrics.py` rebuilds the packed tiles from a fresh download (ids below).

| UE fabric | Poly Haven asset | authors (scan / processing) | scan size (mm) | tile used (cm) | weave peak | use | note |
|---|---|---|---|---|---|---|---|
| T_BRHC_F_Denim_{D,N} | [Denim Fabric 03](https://polyhaven.com/a/denim_fabric_03) | colormass (Photography), Rico Cilliers (Processing) | 271.4 x 271.0 | 27.143 x 27.1 | 1.11 mm | jeans, work overall (cotton 3/1 twill) | true scale |
| T_BRHC_F_Jersey_{D,N} | [Cotton Jersey](https://polyhaven.com/a/cotton_jersey) | colormass (Photography), Rico Cilliers (Processing) | 263.6 x 263.8 | 26.36 x 26.38 | 0.69 mm | t-shirts, knit tops (single jersey) | true scale |
| T_BRHC_F_Pique_{D,N} | [Waffle Pique Cotton](https://polyhaven.com/a/waffle_pique_cotton) | colormass (Photography), Rico Cilliers (Processing) | 280.8 x 276.8 | 10.108 x 9.965 | 2.30 mm | polo shirt (pique knit) | scaled to polo-pique gauge: cells 6.4 x 8.1 mm in the scan -> 2.3 x 2.9 mm (polo pique 2-3 mm cells) |
| T_BRHC_F_Canvas_{D,N} | [Book Pattern](https://polyhaven.com/a/book_pattern) | Rob Tuytel (All) | 300.0 x 300.0 | 30.0 x 30.0 | 1.51 mm | cargo pants (cotton canvas, plain weave) | true scale |
| T_BRHC_F_WoolRib_{D,N} | [Knitted Fleece](https://polyhaven.com/a/knitted_fleece) | colormass (Photography), Rico Cilliers (Processing) | 266.4 x 270.4 | 95.888 x 97.344 | 3.45 mm | fisherman sweater (wool 1x1 rib, chunky gauge) | derived: knit wales 0.96 mm in the scan -> 3.5 mm (chunky wool gauge ~2.9 st/cm), 1x1 rib relief added on alternate wales |
| T_BRHC_F_Suiting_{D,N} | [Poly Wool Herringbone](https://polyhaven.com/a/poly_wool_herringbone) | colormass (Photography), Rico Cilliers (Processing) | 270.1 x 275.7 | 27.008 x 27.57 | 2.41 mm | wool trousers (wool-blend herringbone) | true scale |
| T_BRHC_F_Leather_{D,N} | [Brown Leather](https://polyhaven.com/a/brown_leather) | Rob Tuytel (All) | 400.0 x 400.0 | 20.0 x 20.0 | 24.81 mm | shoes / boots (grain leather) | scaled 0.5: shoe leather grain is finer than the 40 cm upholstery hide |
| T_BRHC_F_LeatherWorn_{D,N} | [Fabric Leather 02](https://polyhaven.com/a/fabric_leather_02) | Rob Tuytel (All) | 500 x 500.0 | 20.0 x 20.0 | 25.00 mm | worn work boots (creased leather) | scaled 0.4 (boot-size creases) |
| T_BRHC_F_Suede_{D,N} | [Scuba Suede](https://polyhaven.com/a/scuba_suede) | colormass (Photography), Rico Cilliers (Processing) | 285.2 x 278.9 | 28.522 x 27.89 | 17.43 mm | ankle boots (suede nap) | true scale |
| T_BRHC_F_Rubber_{D,N} | [Rubber Tiles](https://polyhaven.com/a/rubber_tiles) | Amal Kumar (All) | 2000.0 x 2000.0 | 19.531 x 19.531 | 23.68 mm | shoe soles (rubber) | seam-free 20 cm crop of the 2 m gym-rubber scan, made tileable |

## Garment textures (per garment: T_BRHC_<g>_C / _K / _I)
- Derived from the garments' own MakeHuman / MPFB CC0 diffuse / normal / AO maps (ue_assets_human2/tex, see Content/BRHuman/CREDITS.md):
  male_casualsuit05/06, male_worksuit01, joepal crude t-shirt female, namuhekam male polo shirt, cortu cargo pants, toigo wool pants,
  toigo fisherman sweater, shoes02/03/05/06, toigo ankle boots male/female. CC0.
- Construction maps (seams, topstitching, hems, rib bands, buttons, fold wrinkles) are generated procedurally from the garment meshes
  (bake_garment.py): CC0 (own work).
- No photo of any person was used.


## Garment -> fabric layers (bake_garment.py G / plan.json)
| variant | slot | garment bake | layer A | layer B (where) |
|---|---|---|---|---|
| m01h | cloth_malecasualsuit06 | casualsuit06 | Jersey (tee) | Denim (jeans: islands below the pelvis) |
| m01h | cloth_shoes05 | shoes05 | Leather (synthetic upper) | Rubber (sole: z < 2.2 cm or facing down) |
| f01h / f03h | cloth_joepalcrudetshirtfemale | tshirt_f (f03h: tinted macro) | Jersey | - |
| f01h / f02 | cloth_toigowoolpants | woolpants | Suiting (wool herringbone) | - |
| f01h | cloth_shoes06 | shoes06 | Leather | Rubber |
| f03h / m04h | cloth_cortucargopants | cargo | Canvas | - |
| f03h | cloth_toigoanklebootsmale | bootsm | Suede | Rubber |
| m04h | cloth_namuhekammalepoloshirt | polo (tinted macro) | Pique | - |
| m04h / m02 | cloth_shoes03 | shoes03 | Leather (polished: roughness x0.55) | Rubber |
| m02 | cloth_malecasualsuit05 | casualsuit05 | Canvas (jacket) | Denim (jeans) |
| f02 | cloth_toigofishermansweater | sweater | WoolRib | - |
| f02 | cloth_toigoanklebootsfemale | bootsf | Suede | Rubber |
| m03 | cloth_maleworksuit01 | worksuit01 | Denim (overall) | Jersey (white undershirt: bright islands) |
| m03 | cloth_shoes02 | shoes02 | LeatherWorn | Rubber |

## Body skin (secondary)
- T_BRHC_SkinMicro_N / _M: procedural skin micro-relief tile (furrow lattice + pores), own work, CC0.
- T_BRHC_<v>_SkinN: the variant's MakeHuman skin normal map (m02 only has one; CC0) + procedurally baked creases, own work, CC0.
