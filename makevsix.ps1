Push-Location editors\vscode
npx --yes @vscode/vsce package --allow-missing-repository -o ..\..\build\newpy-lang-0.4.0.vsix
Pop-Location
code --install-extension build\newpy-lang-0.4.0.vsix --force