using IOToolkit;
using ReactiveUI;
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Linq;
using System.Reactive.Disposables;
using System.Reactive.Linq;
using System.Text;
using System.Threading.Tasks;

namespace IOUITester.ViewModel
{
    public class MainViewModel : ReactiveObject, IActivatableViewModel
    {
        public ViewModelActivator Activator { get; }

        public MainViewModel()
        {
            Activator = new ViewModelActivator();

            this.WhenActivated(disposables =>
            {
                IODeviceController.Load();

                var ioDev1 = IODeviceController.GetIODevice("extDev1");

                Enumerable
                    .Range(0, 4)
                    .ToList()
                    .ForEach(_idx =>
                    {
                        ioDev1.BindAction(
                            $"PlayVideo_{_idx}",
                            InputEvent.IE_Pressed,
                            _key =>
                            {
                                if (_key == "A")
                                {
                                    ioDev1.SetDO(IOKeyCode.OAxis_00, 1);
                                    ioDev1.SetDO(IOKeyCode.OAxis_02, 1);

                                    IODeviceController.Unload();
                                    IODeviceController.Load();
                                }
                                else if (_key == "B")
                                {
                                    ioDev1.SetDO(IOKeyCode.OAxis_00, 0);
                                    ioDev1.SetDO(IOKeyCode.OAxis_02, 0);
                                }
                                else if (_key == "C")
                                {
                                    ioDev1.SetDO(IOKeyCode.OAxis_250, 64);
                                }

                                Debug.WriteLine(
                                    $"[{DateTime.Now:HH:mm:ss.fff}] ComboKey [{_key}] Pressed"
                                );
                                // ioDev1.SetDOOn("Output");
                            }
                        );

                        ioDev1.BindAction(
                            $"PlayVideo_{_idx}",
                            InputEvent.IE_Released,
                            _key =>
                            {
                                Debug.WriteLine(
                                    $"[{DateTime.Now:HH:mm:ss.fff}] ComboKey [{_key}] Released"
                                );

                                // ioDev1.SetDOOff("Output");
                            }
                        );
                    });

                // Update 定时器
                Observable
                    .Interval(TimeSpan.FromMilliseconds(50))
                    .ObserveOn(RxApp.MainThreadScheduler)
                    .Subscribe(_ => IODeviceController.Update())
                    .DisposeWith(disposables);

                // 清理
                Disposable
                    .Create(() =>
                    {
                        IODeviceController.Unload();
                        Debug.WriteLine("Disposed...");
                    })
                    .DisposeWith(disposables);
            });
        }
    }
}
