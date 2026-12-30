# GraphicsEngine_GL

GraphicsEngine_GL is a **C++17 3D engine and scene editor** built on OpenGL 3.3 Core. You can assemble a scene from game objects, attach C++ components, test it in the editor and build a standalone Linux game from the same scene file.

![GraphicsEngine_GL editor showing a forest model in the Scene view, with the Hierarchy on the left, the Inspector on the right and the Asset Browser below](GraphicsEngine_GL/docs/images/editor.png)

*The editor with an example forest scene loaded. New projects start empty.*

The editor has two views of the same world. **Scene** gives you a free camera for placing objects. **Game** shows the active game camera with the in-game UI overlaid. Press **Play** to run the simulation and **Stop** to return to the state you were editing.

[Features](#current-features) · [Physics](#physics-in-action) · [New project](#start-an-empty-project) · [First scene](#create-your-first-scene) · [Components](#write-a-c-component) · [Standalone game](#build-a-standalone-game) · [Roadmap](#roadmap) · [License](#license)

## Current features

### Scene editor

- **Hierarchy** — Create, name and delete objects. Drag an object onto another to make it a child, or onto the scene root to detach it. Children follow changes to parent position and rotation. Scale stays independent.
- **Inspector** — Edit position, rotation in degrees and scale. Search registered component types, attach or remove components and edit their exposed fields.
- **Asset Browser** — Browse and filter files, create folders, scenes and C++ components, and copy external files into the current folder by dropping them into the editor. Drag assets from the browser into compatible Inspector fields.
- **Scene files** — Save objects, parent names, transforms and component values as plain text in `.sav` files. Parents are resolved by name when loading, so give objects unique names.
- **Playback** — Play saves a snapshot by appending `.mapbck` to the scene filename. Pause and Resume keep that snapshot. Stop reloads it and discards changes made during playback. Use **File → Save Scene** while stopped to persist edits to the actual `.sav`.

### Built-in components

An empty project has eleven built-in component types available in the Inspector. They are registered in the [project manifest](GraphicsEngine_GL/Engine.projectFile) and can be attached to objects once you create a scene.

| Component | What it does |
| --- | --- |
| [Model](GraphicsEngine_GL/GraphicsEngine_GL/Model/Model.cpp) | Imports meshes with Assimp, triangulates faces, generates smooth normals where needed and draws indexed geometry. One optional RGB texture is shared across the model's meshes. |
| [Animator](GraphicsEngine_GL/GraphicsEngine_GL/Animator/Animator.h) | Plays clips embedded in a model. Select the clip by index, adjust speed, loop it or enable **Play On Start**. The default path uses CPU skinning. The importer accepts up to 48 bones per mesh. |
| [Light](GraphicsEngine_GL/GraphicsEngine_GL/Light/Light.cpp) | Registers a positional light with the world and updates its position and RGB color. The active shader determines how those values affect the image. |
| [CameraComponent](GraphicsEngine_GL/GraphicsEngine_GL/Camera/CameraComponent.h) | Defines a game camera with local position and rotation offsets. The enabled, initialized camera with the lowest numeric **Priority** wins. |
| [RigidBody](GraphicsEngine_GL/GraphicsEngine_GL/Rigidbody/RigidBody.h) | Controls mass, gravity, friction, restitution and slope behavior. Gameplay code can apply forces and impulses or set velocity. |
| [BoxCollider](GraphicsEngine_GL/GraphicsEngine_GL/BoxCollider/BoxCollider.h) | Defines a box by width, height and depth. |
| [SphereCollider](GraphicsEngine_GL/GraphicsEngine_GL/SphereCollider/SphereCollider.h) | Defines a sphere by radius. |
| [CapsuleCollider](GraphicsEngine_GL/GraphicsEngine_GL/CapsuleCollider/CapsuleCollider.h) | Provides a capsule shape with radius and height controls. |
| [AudioSource](GraphicsEngine_GL/GraphicsEngine_GL/Audio/AudioSource.h) | Plays WAV, MP3 or FLAC audio through miniaudio. Supports play on awake, looping, pitch, volume, spatialization, distance limits and rolloff. |
| [AudioListener](GraphicsEngine_GL/GraphicsEngine_GL/Audio/AudioListener.cpp) | Updates the listener's position and orientation. Attach it to an object with a `CameraComponent` so it can bind to the audio engine. |
| [UIComponent](GraphicsEngine_GL/GraphicsEngine_GL/GameUI/UIComponent.cpp) | Loads an RmlUi `.rml` document. Enable **Visible** to show it over the game camera. Use RCSS for styling. |

### Rendering and UI

[WorldController](GraphicsEngine_GL/GraphicsEngine_GL/Controllers/Worlds/WorldController.cpp) renders depth-tested geometry into separate Scene and Game framebuffers in the editor. Each pass sets the camera, model and lighting uniforms, draws the objects and displays wireframe collider outlines. The [shader classes](GraphicsEngine_GL/GraphicsEngine_GL/Shader/) compile and link the GLSL program at startup and report errors in the console.

Dear ImGui draws the editor. RmlUi draws the in-game interface over the Game view. C++ components can respond to button clicks, change text and read or set slider values through [GameUIController](GraphicsEngine_GL/GraphicsEngine_GL/Controllers/GameUI/GameUIController.h).

### Physics in action

![GraphicsEngine_GL switching from Edit to Play mode. Blocks fall and spheres roll down ramps while the Inspector updates the selected sphere's transform.](GraphicsEngine_GL/docs/images/physics-drop.gif)

Watch **Ball Left** in the Inspector as the editor enters **Play** mode. Its Y position drops as it falls, then its rotation changes as it rolls down the ramp. The wireframes show the collision shapes. The ramps and ground stay fixed.

<details>
<summary>Compare the full editor in Edit and Play modes</summary>

| Edit mode | Play mode |
| --- | --- |
| [![Two spheres and four blocks suspended above fixed ramps and a platform in Edit mode](GraphicsEngine_GL/docs/images/physics-edit.png)](GraphicsEngine_GL/docs/images/physics-edit.png) | [![The spheres rolling down the ramps and the blocks stacked on the platform in Play mode](GraphicsEngine_GL/docs/images/physics-play.png)](GraphicsEngine_GL/docs/images/physics-play.png) |

The Inspector shows the orange sphere's position, rotation and rigid body settings. Click either screenshot to see it at full size.

</details>

[Bullet](GraphicsEngine_GL/GraphicsEngine_GL/Controllers/Physics/PhysicsWorld.cpp) advances in fixed **1/60 s** steps while the scene is running. Default gravity is `(0, -9.81, 0)`. Pair a `RigidBody` with one collider on the same object. If several are present, the engine checks box, sphere and capsule in that order. Set **LockObject** or zero mass for a static body. Size the collider separately from the visible model.

## Start an empty project

With this setup, the editor opens with an empty **Hierarchy** and **Asset Browser**. You can create your first scene before importing any assets.

Run the commands below from the directory containing [CMakeLists.txt](GraphicsEngine_GL/CMakeLists.txt) and `Engine.projectFile`. From the repository root, run `cd GraphicsEngine_GL` first.

### Requirements

- Linux with a C compiler, a C++17 compiler, Make or Ninja, Python 3 and **CMake 3.22+**. The bundled Assimp sets the effective CMake minimum. The editor's rebuild command uses POSIX process APIs.
- OpenGL development files, GLFW 3 and FreeType development libraries. Running the editor requires a graphical session with an OpenGL 3.3 Core context.
- The [third-party directory](GraphicsEngine_GL/GraphicsEngine_GL/ThirdParty/include/) contains GLAD, Dear ImGui, Assimp, Bullet, RmlUi, miniaudio and stb_image. CMake builds the included libraries and links the system GLFW library.

### Prepare a fresh checkout

Use a fresh copy of the project and a new build directory. If you already have a project, keep its manifest, startup scene and `Assets/` folder intact. That folder can contain source code as well as game content.

1. In [Engine.projectFile](GraphicsEngine_GL/Engine.projectFile), keep the eleven built-in entries whose header and source paths begin with `GraphicsEngine_GL/`. Omit project-specific entries that point into a build directory. CMake checks every listed file during configuration, even when no scene is loaded.
2. In [GraphicsEngine_GL/Generated/RegisterComponents.h](GraphicsEngine_GL/GraphicsEngine_GL/Generated/RegisterComponents.h), set the existing declaration to `std::string LastLoadedWorld = "";`. CMake uses this value to generate the startup header. An empty string skips scene loading in the editor.
3. Keep the editor build directory directly under the project directory. The editor uses the parent directory to find `Lato-Regular.ttf` and rebuild C++ components.

### Compile and launch

```bash
cmake -S . -B cmake-build-editor -DGE_PLAY=OFF
cmake --build cmake-build-editor --target GraphicsEngine_GL --parallel 4

mkdir -p cmake-build-editor/Assets
cp -n GraphicsEngine_GL/vertex.glsl GraphicsEngine_GL/fragment.glsl Lato-Regular.ttf cmake-build-editor/
(cd cmake-build-editor && ./GraphicsEngine_GL)
```

Set your IDE's **working directory** to `cmake-build-editor/`. The two GLSL files and font are engine resources. They stay outside `Assets/`, which starts empty.

On first launch, the **Scene** view shows the background and the **Game** view has no assigned camera. Play becomes available after you create or open a scene. If you close the editor with the startup path still empty, double-click your saved scene in the Asset Browser to reopen it.

## Create your first scene

1. In the **Asset Browser**, click **+ Scene**, choose a name and click **Create Scene**. The editor creates a `.sav` file in the current folder and adds one empty game object to the Hierarchy. This is the first object in the project.
2. To use the **Game** view, select that object and choose **Inspector → + Add Component → CameraComponent**. An unrotated camera faces the negative Z axis.
3. Choose **File → Save Scene**, then **File → Reload Scene**. Loading initializes the camera's framebuffer. The Game view will show the background until you add visible content.

### Editor controls

| Action | Control |
| --- | --- |
| Move the Scene camera | **W / S** forward and back, **A / D** strafe |
| Look around | Hold the **right mouse button** and move the mouse |
| Open a saved scene | Double-click a `.sav` in the Asset Browser while stopped |
| Copy, paste or rename an asset | **Ctrl+C**, **Ctrl+V** or **F2** in the Asset Browser |
| Create a child | Right-click the parent in the Hierarchy and select **Create Empty as Child** |

### Import your own assets

Drop files into the Asset Browser to copy them into the current folder. Model, texture, audio and UI paths are relative to `Assets/`. Preserve the directory structure of any external buffers or other files your assets depend on.

- **Models and textures** — Choose **GameObject → Create Model**. Drag your model and optional texture into their Inspector slots, then click **Load Model**. The model slot accepts OBJ, FBX, glTF, GLB, DAE, 3DS and STL. PNG and JPEG work as texture inputs.
- **Animation** — Attach `Animator` to the same object as a `Model` containing animation clips. Clip indices start at zero.
- **Audio and UI** — Drop an audio file onto an `AudioSource` or an RML document onto a `UIComponent`. Enable **Visible** to display the document in the Game view.

> [!NOTE]
> If a textured model appears black, check the shader uniforms. The [vertex shader](GraphicsEngine_GL/GraphicsEngine_GL/vertex.glsl) declares a `mat3 normalMatrix` while the renderer uploads a `mat4`. The [fragment shader](GraphicsEngine_GL/GraphicsEngine_GL/fragment.glsl) declares one light position and color while the renderer sends `numLights`, `lightPos[]` and `lightColor[]`. These declarations must match the uploads in `WorldController::DrawMatrix` and `WorldController::UpdateLights` for lighting to work correctly.

## Write a C++ component

1. With a scene open and stopped, choose **Asset Browser → + Component** and enter a unique C++ class name. The editor copies the [header](GraphicsEngine_GL/GraphicsEngine_GL/Component/ExampleComponent.h) and [implementation](GraphicsEngine_GL/GraphicsEngine_GL/Component/ExampleComponent.cpp) templates into the current asset folder, updates the manifest, saves a scene backup and requests a rebuild.
2. Edit the new source files. Implement behavior in `Update()` and expose editable fields in `VisitFields`. Use `GetAttachedGameObject()` to access the owner and `GetComponent<T>()` to find other components on it.
3. Choose **Reload C++ Code** while stopped. The editor runs CMake, rebuilds and restarts, then restores the backup. Select an object and attach your new type through **Inspector → + Add Component**.

The renderer can call an object's `Update()` once per view. Account for repeated calls when processing input or changing game state. For UI buttons, `WasButtonClicked()` consumes a pending click when it returns true.

### How registration and saving work

- [generate_components.py](GraphicsEngine_GL/generate_components.py) reads each component's `class`, registry `name` and `header` from the manifest. CMake compiles the corresponding `source` and the generated `RegisterComponents.cpp`. Keep the registry name unique and consistent with `GetTypeName()`.
- [ComponentRegistry](GraphicsEngine_GL/GraphicsEngine_GL/Component/ComponentRegistry.h) creates components for the Inspector and the [scene loader](GraphicsEngine_GL/GraphicsEngine_GL/Controllers/Worlds/WorldLoader.cpp). `AddComponent<T>()` returns the existing instance if the object already has that type.
- [SerializableComponent](GraphicsEngine_GL/GraphicsEngine_GL/Component/SerializableComponent.h) uses the same field list for reading and writing that the [Inspector](GraphicsEngine_GL/GraphicsEngine_GL/Controllers/UI/ImGuiFieldVisitor.h) uses for editing. Expose `float`, `int`, `bool` and `std::string` values in `VisitFields`. Values are stored **in field order**. Changing the list can require migrating saved scenes.
- [Engine](GraphicsEngine_GL/GraphicsEngine_GL/Engine/Engine.cpp) registers project components and assembles the controllers. [Application](GraphicsEngine_GL/GraphicsEngine_GL/Application.cpp) runs their `Init`, `PreUpdate`, `Update` and `PostUpdate` methods and cleans them up in reverse order.

## Build a standalone game

**Play in the editor** takes a snapshot before running the current world. **A Play build** starts directly in the saved world without the editor panels. Both CMake configurations produce an executable named `GraphicsEngine_GL`, so use separate build directories.

On Linux, **building with `-DGE_PLAY=ON` automatically creates `cmake-build-play/GraphicsEngine_GL.AppImage`** after linking the game, provided CMake finds `linuxdeploy` and all files listed in `GE_PLAY_FILES` at configure time. Automatic packaging is on by default. The commands below explicitly enable packaging in case a previous build disabled it.

Before configuring Play, save a scene with an enabled camera. Set `LastLoadedWorld` in [the source header](GraphicsEngine_GL/GraphicsEngine_GL/Generated/RegisterComponents.h) to the path of your own `.sav` file, including the `Assets/` prefix. Use a path relative to the build directory so the packaged game can find it. Check this setting after **Reload C++ Code**, which can write an absolute path.

```bash
cmake -S . -B cmake-build-play -DGE_PLAY=ON -DGE_AUTO_PACKAGE=ON \
  '-DGE_PLAY_FILES=Assets;vertex.glsl;fragment.glsl;Lato-Regular.ttf'
cmake --build cmake-build-play --target CheckPlayAssets
cmake --build cmake-build-play --target GraphicsEngine_GL --parallel 4
(cd cmake-build-play && ./GraphicsEngine_GL)
```

On Linux, `PreparePlayAssets` links resources from `GE_EDITOR_DIR`, which defaults to `cmake-build-editor/`. Existing local files are preserved. The explicit `GE_PLAY_FILES` list packages your own `Assets/` directory and the engine resources without requiring any demo files. The standalone game opens the saved `.sav` directly.

### AppImage packaging options

CMake searches [tools/](GraphicsEngine_GL/tools/) for `linuxdeploy`. To specify an executable, pass `-DLINUXDEPLOY=/absolute/path/to/linuxdeploy`. If a tool or resource is missing, CMake warns and skips automatic packaging. Restore the missing inputs and rerun the configure and build commands above.

Use `-DGE_AUTO_PACKAGE=OFF` for a binary-only build. To regenerate the AppImage manually, for example after deleting it, run the packaging target directly.

```bash
cmake --build cmake-build-play --target PlayPackage
```

[package_game.py](GraphicsEngine_GL/package_game.py) copies the selected resources into `usr/share/game` and launches the binary from there. Review the contents of `Assets/` before distribution, since selecting the whole folder includes component sources and backups. `CheckPlayAssets` validates the listed paths only. Test the actual scene and UI in the package, especially fonts. [GameUIController](GraphicsEngine_GL/GraphicsEngine_GL/Controllers/GameUI/GameUIController.cpp) looks one directory above the working directory for Lato, while the packager places it inside the game directory.

## Roadmap

### Integrated build settings

Add a **Build Settings** panel to the editor so each project can define how its standalone game starts and appears on the desktop.

- [ ] **Main scene** — Pick a saved scene from the Asset Browser, verify it exists and include it in the build. Leave the selection empty in a new project until the developer chooses a startup scene.
- [ ] **Executable name** — Set the game binary's filename and use it consistently in the launcher and AppImage output.
- [ ] **Application icon** — Select an image from the project, preview it in the editor and use it for the packaged game and its desktop entry.
- [ ] Save these settings per project and apply them when building from the editor or the command line.

### Rendering

The current renderer uses one shared GLSL program, supports one texture per model and clears each view to a solid color. The following tasks describe proposed extensions.

#### Materials

- [ ] Create reusable material assets with a base color, texture references and surface parameters such as specular strength and shininess.
- [ ] Assign materials per mesh, edit them in the Inspector and save references with the scene.
- [ ] Import material assignments from Assimp and provide a default material for missing textures.

#### Shaders

- [ ] Align the GLSL normal matrix, light arrays and light count with the C++ renderer. Test scenes with zero, one and several lights.
- [ ] Let materials choose a shader program and expose its editable uniforms in the Inspector.
- [ ] Reload edited GLSL files without restarting the editor. Show compile and link errors in the editor and keep the last working program active on failure.

#### Skybox

- [ ] Load six images into a cubemap and let each scene select its environment.
- [ ] Render the skybox behind opaque geometry in both Scene and Game. Apply camera rotation without translation so the horizon stays distant as the camera moves.
- [ ] Save the selection with the scene, include the cubemap in Play builds and retain the solid background when no skybox is assigned.

## License

The original GraphicsEngine_GL source code, documentation and media are licensed under [Creative Commons Attribution-NonCommercial 4.0 International (CC BY-NC 4.0)](https://creativecommons.org/licenses/by-nc/4.0/).

You may share and adapt this work for **noncommercial purposes**. When sharing it, credit [xavifm](https://github.com/xavifm) and [GraphicsEngine_GL](https://github.com/xavifm/GraphicsComputing-UTHUB), link to the license and indicate any changes. For commercial use, contact the rights holder for separate permission.

Third-party libraries, tools, fonts, models and other assets retain their respective licenses. See the [full license text](LICENSE) for the terms that apply to the original project.
