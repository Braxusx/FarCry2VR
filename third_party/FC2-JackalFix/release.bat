copy bin\FC2JackalFix.asi data\bin\plugins\FC2JackalFix.asi
if not exist data\bin\dinput8.dll (
    curl -fL -o dinput8-Win32.zip https://github.com/ThirteenAG/Ultimate-ASI-Loader/releases/download/Win32-latest/dinput8-Win32.zip || exit /b 1
    7z e dinput8-Win32.zip dinput8.dll -odata\bin -y || exit /b 1
    del dinput8-Win32.zip
)

7z a "FC2JackalFix.zip" ".\data\*" .\THIRD_PARTY.md ^
-xr!*\.gitkeep
