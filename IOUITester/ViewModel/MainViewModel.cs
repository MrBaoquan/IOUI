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
                                Key _param1 = "OAxis_241";
                                Key _param2 = "OAxis_242";
                                if (_key == "A")
                                {
                                    ioDev1.SetDO(IOKeyCode.OAxis_240, 2);
                                    ioDev1.SetDO(_param1, 0x0000);
                                    ioDev1.SetDO(_param2, 1024);
                                    ioDev1.DOImmediate();
                                }
                                else if (_key == "B")
                                {
                                    ioDev1.SetDO(IOKeyCode.OAxis_240, 2);
                                    ioDev1.SetDO(_param1, 0x0000);
                                    ioDev1.SetDO(_param2, 0);
                                    ioDev1.DOImmediate();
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
