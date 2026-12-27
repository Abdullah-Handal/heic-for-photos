# HEIC for Photos

Opens iPhone photos (`.heic`) and iPhone videos (`.mov`) in the Photos app of Windows 10, and shows their previews in your folders.

<p align="center"><a href="https://github.com/Abdullah-Handal/heic-for-photos/releases/latest/download/heic-for-photos-setup.exe"><b>Download for Windows</b></a></p>

<p align="center">One setup file. Windows 10 version 2004 or newer, 64-bit. Free for noncommercial use.</p>

**[SCREENSHOT GOES HERE: docs/screen-photos.png, the Photos app with a made-up picture open, no private photo]**

## The problem it fixes

iPhones usually save photos and videos in a format called HEVC. Some Windows 10 PCs have no decoder for it, the part that turns such a file into a picture. Then `.heic` photos and many iPhone videos do not open, and their folders show no previews.

HEIC for Photos adds that decoder. Your files are not converted or changed.

## What works and what does not

| Where | Does it work? |
| --- | --- |
| Photos app | Yes, `.heic` and `.mov` |
| Previews in folders | Yes, `.heic` and `.mov` |
| Movies & TV app | **No.** You hear the sound, but the picture stays black |

Movies & TV cannot be repaired from here: Windows lets Store apps start only Microsoft's own add-ons of this kind. Photos can use this one because it runs as a normal program. So open your videos in Photos.

I tested 36 photos and 12 videos from an iPhone. Windows opened all of them and made a preview for each. Videos filmed upright show the right way up, and a 10-bit HDR video plays in Photos.

**Tested only on** one PC with Windows 10 Home 22H2.

**Not tested:**

- Windows 11
- a PC whose graphics chip cannot decode HEVC
- other file types, such as `.mp4`

## Before you install it

- **Warnings.** The setup is not code-signed, so Windows may warn you when you start it. The code is here for you to read.
- **A Windows update could stop it.** Microsoft does not describe the setting that makes Photos accept this decoder. I found it by testing, and Microsoft can change it at any time.
- **Patents.** HEVC is covered by patents. In some countries you may need a license from the patent owners to use or pass on an HEVC decoder. This project does not give you one.
- **What it changes.** It adds a folder of about 100 MB, `%LOCALAPPDATA%\Programs\HevcDecoder`, and some registry entries for your Windows user only. It changes no Microsoft file. It also makes the folder previews of all your `.mov` files, not only those from an iPhone.
- **No automatic updates.** Look here for a new version from time to time. This matters because the decoder also reads files that other people send you.
- **Your data.** The decoder's own code does not contact any server and keeps no log.

If you already have Microsoft's HEVC Video Extensions, you do not need this.

## How to install it

1. Download `heic-for-photos-setup.exe` from this page.
2. Double-click it. Do not use "Run as administrator": it needs no administrator rights, and it installs only for the user who starts it.
3. If Windows shows "Windows protected your PC", click **More info**, then **Run anyway**. Do this only with a file you downloaded from this page.
4. Follow the steps. If the setup finds another HEVC decoder, it stops and changes nothing.
5. If Photos is open, close it once.

**A `.heic` photo still does not open?** Photos also need Microsoft's **HEIF Image Extensions**. My PC already had them. If yours does not, look for that name in the Microsoft Store.

## Open the files in Photos every time

The setup does not choose an app for you. Do this once with a `.heic` file and once with a `.mov` file:

1. Right-click the file.
2. Choose **Open with**, then **Choose another app**.
3. Click **Photos**.
4. Tick **Always use this app** and click **OK**.

Do not skip the `.mov` file: if your videos open in Movies & TV, the picture stays black.

## How to remove it

Open the Windows **Settings**, then **Apps**, find **HEIC for Photos** and click **Uninstall**. Your photos and videos are not touched. If you chose Photos to open these files, that choice stays.

If you want to install Microsoft's own HEVC add-on later, remove this one first.

<details>
<summary><b>Known limits</b></summary>

- iPhone HDR videos are shown in ordinary colors, without the extra brightness of HDR. On a very busy PC a 4K one can stutter. Their previews in folders look a little pale.
- Greyscale `.heic` pictures do not open, and neither does a rare kind that stores full color detail (4:4:4).
- Windows sometimes keeps a damaged video open for a while after it tried to make the preview. Until then you cannot delete that file.
- Programs that you start as administrator do not see the decoder.

</details>

## Build it yourself

You need Python and the FFmpeg package named in [NOTICE.md](NOTICE.md). In a command window, in the project folder:

1. Get the compiler: `python -m pip install --target tools ziglang==0.17.1`
2. Copy the folders `include` and `lib` of the FFmpeg package into `tools\ffmpeg`. Then make a folder `tools\ffmpeg\bin` with only these three files from the package's `bin` folder: `avcodec-63.dll`, `avutil-61.dll` and `swresample-7.dll`.
3. Run `native\build.cmd`, then `native\install.cmd`.

`native\uninstall.cmd` takes the decoder out again. After that you can delete the folder `%LOCALAPPDATA%\Programs\HevcDecoder`.

The setup file is made with Inno Setup 7. Install it into `tools\inno`, then run `publish\installer\build.cmd`. The finished file lies in `publish\installer\out`.

## License

[PolyForm Noncommercial 1.0.0](LICENSE.md), © 2026 Abdullah Handal. In short:

- You may use it, change it and share it for any noncommercial purpose.
- You may not sell it, or use it or anything built from its code commercially.
- Whatever you share must keep the license and this line: `Required Notice: Copyright 2026 Abdullah Handal (https://github.com/Abdullah-Handal/heic-for-photos)`

The license text is what counts, not this summary. For commercial use, ask me first.

If you write your own program from this idea, please mention this repo.

The decoding is done by FFmpeg, by the FFmpeg developers. It is included under its own license (GNU LGPL v3), and the noncommercial rule does not apply to it. See [NOTICE.md](NOTICE.md).

This project is not made or approved by Microsoft or Apple.
