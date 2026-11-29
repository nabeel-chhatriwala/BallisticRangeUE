# W8 FACE: one editor session = import the old-set heads (face_import_list.txt) + fix the h-set LOD settings (fix_list.txt)
D = r"C:\Users\confido_employee\ue_scripts\human3"
exec(open(D + r"\import_faces.py").read(), {"__file__": D + r"\import_faces.py", "__name__": "__main__"})
exec(open(D + r"\fix_lods.py").read(), {"__file__": D + r"\fix_lods.py", "__name__": "__main__"})
