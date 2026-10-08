import subprocess
import os

pdf_path = r'O:\DevModules\IODevice\IOUI\MP-YDL\影动力播控平台标准协议V1.0.09.pdf'
output_dir = r'O:\DevModules\IODevice\IOUI\MP-YDL\pdf_pages'
os.makedirs(output_dir, exist_ok=True)

# Use pdftoppm if available
try:
    subprocess.run(['pdftoppm', '-png', '-r', '200', pdf_path, os.path.join(output_dir, 'page')], check=True)
    print("pdftoppm succeeded")
except Exception as e:
    print(f"pdftoppm failed: {e}")
    # Try magick/convert
    try:
        subprocess.run(['magick', '-density', '200', pdf_path, os.path.join(output_dir, 'page-%02d.png')], check=True)
        print("magick succeeded")
    except Exception as e2:
        print(f"magick failed: {e2}")

# List output
for f in sorted(os.listdir(output_dir)):
    print(f)
