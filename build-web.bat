@echo off
emcmake cmake -B build-web -DCMAKE_BUILD_TYPE=Release
if errorlevel 1 exit /b 1
cmake --build build-web --config Release
if errorlevel 1 exit /b 1
echo.
echo Serve with: npx --yes serve build-web
echo Then open swarm.html
