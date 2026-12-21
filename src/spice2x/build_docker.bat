docker build --pull external/docker -t spicetools/deps
if errorlevel 1 exit /b %errorlevel%
docker build --build-context gitroot=%cd%/../../.git . -t spicetools/spice
if errorlevel 1 exit /b %errorlevel%
docker run --rm -i -v %cd%/dist:/src/src/spice2x/dist -v %cd%/bin:/src/src/spice2x/bin -v %cd%/.ccache:/src/src/spice2x/.ccache spicetools/spice %*
exit /b %errorlevel%
