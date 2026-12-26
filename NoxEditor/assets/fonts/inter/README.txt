Inter 4.1 (https://github.com/rsms/inter, release v4.1, Inter-4.1.zip, extras/ttf)
Licensed under the SIL Open Font License 1.1 (OFL.txt).

The engine's UI font everywhere (docs/plans/Editor_UI_Overhaul_Plan_2026-12.md): the editor, game UI during the editor's Play, the
UI Studio preview and packaged games (NoxRuntime). NoxCore's RegisterEngineUIAssets makes Inter-Regular.ttf the default font
and registers the named fonts "Regular", "Medium", "SemiBold", "Bold" and "Italic" for widgets that ask for a weight
(UIElement FontName). UI text that names its own font file keeps it. (The 3D world text component's default font is not
NoxUI's and stays Open Sans.)
