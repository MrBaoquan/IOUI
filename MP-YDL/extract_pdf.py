import PyPDF2

reader = PyPDF2.PdfReader(r'O:\DevModules\IODevice\IOUI\MP-YDL\影动力播控平台标准协议V1.0.09.pdf')
print('Pages:', len(reader.pages))
for i, page in enumerate(reader.pages):
    text = page.extract_text()
    if text:
        print(f'--- Page {i+1} ---')
        print(text)
