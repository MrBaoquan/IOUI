import pdfplumber

with pdfplumber.open(r'O:\DevModules\IODevice\IOUI\MP-YDL\影动力播控平台标准协议V1.0.09.pdf') as pdf:
    print('Pages:', len(pdf.pages))
    for i, page in enumerate(pdf.pages):
        text = page.extract_text()
        if text:
            print(f'--- Page {i+1} ---')
            print(text)
        else:
            print(f'--- Page {i+1} (no text) ---')
