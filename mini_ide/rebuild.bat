cd ..
call rebuild.bat
cd mini_ide
..\build\newpyc.exe build --force
..\build\newpyc.exe run
